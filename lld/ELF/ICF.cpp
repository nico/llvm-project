//===- ICF.cpp ------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// ICF is short for Identical Code Folding. This is a size optimization to
// identify and merge two or more read-only sections (typically functions)
// that happened to have the same contents. It usually reduces output size
// by a few percent.
//
// In ICF, two sections are considered identical if they have the same
// section flags, section data, and relocations. Relocations are tricky,
// because two relocations are considered the same if they have the same
// relocation types, values, and if they point to the same sections *in
// terms of ICF*.
//
// Here is an example. If foo and bar defined below are compiled to the
// same machine instructions, ICF can and should merge the two, although
// their relocations point to each other.
//
//   void foo() { bar(); }
//   void bar() { foo(); }
//
// If you merge the two, their relocations point to the same section and
// thus you know they are mergeable, but how do you know they are
// mergeable in the first place? This is not an easy problem to solve.
//
// What we are doing in LLD is to partition sections into equivalence
// classes. Sections in the same equivalence class when the algorithm
// terminates are considered identical. Here are details:
//
// 1. First, we partition sections using their hash values as keys. The hash
//    covers section contents and relocations. A relocation to another ICF
//    candidate contributes the target's hash, propagated for a few rounds,
//    so the hash also covers sections a few relocation hops away.
//
// 2. Next, we split each equivalence class by comparing everything except
//    relocation targets (equalsConstant). These properties never change, so
//    this step runs once.
//
// 3. Then we split classes by comparing relocation targets (equalsVariable),
//    which are considered equivalent if they are in the same equivalence
//    class. A split may make two relocations that targeted the same class
//    target different classes, so we repeat this step until no class splits.
//
// 4. For each equivalence class C, pick an arbitrary section in C, and
//    merge all the other sections in C with it.
//
// Step 1 must give identical sections the same hash. A collision only costs
// step 2 time, and the more relocation hops step 1 covers, the fewer
// iterations step 3 needs.
//
// We parallelize each step so that multiple threads can work on different
// equivalence classes concurrently.
//
//===----------------------------------------------------------------------===//

#include "ICF.h"
#include "Config.h"
#include "InputFiles.h"
#include "LinkerScript.h"
#include "OutputSections.h"
#include "SymbolTable.h"
#include "Symbols.h"
#include "SyntheticSections.h"
#include "Target.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/TimeProfiler.h"
#include "llvm/Support/xxhash.h"
#include <algorithm>
#include <atomic>

using namespace llvm;
using namespace llvm::ELF;
using namespace llvm::object;
using namespace lld;
using namespace lld::elf;

namespace {
class ICF {
public:
  ICF(Ctx &ctx) : ctx(ctx) {}
  void run();

private:
  // A class: positions [begin, end) of `order`.
  struct Range {
    uint32_t begin, end;
  };
  using EqualsFn = bool (ICF::*)(uint32_t, uint32_t);

  bool segregate(EqualsFn eq);

  bool constantEq(const InputSection *a, ArrayRef<Elf_Rela> relsA,
                  const InputSection *b, ArrayRef<Elf_Rela> relsB);

  void hashRelocs(const InputSection &sec, ArrayRef<Elf_Rela> rels, uint64_t &h,
                  SmallVectorImpl<uint32_t> &edges);
  ArrayRef<Elf_Rela> getRelas(const InputSection *s) const;

  bool equalsConstant(uint32_t a, uint32_t b);
  bool equalsVariable(uint32_t a, uint32_t b);

  ArrayRef<uint32_t> edgesOf(uint32_t i) const {
    ArrayRef<uint32_t> edges = chunkEdges[i / chunkSize];
    size_t begin = i % chunkSize ? edgeEnd[i - 1] : 0;
    return edges.slice(begin, edgeEnd[i] - begin);
  }

  static constexpr size_t chunkSize = 1024;

  Ctx &ctx;
  // The candidates, in input order. A candidate's eqClass[0] is eqClassBase +
  // its index here; any other section in ctx.inputSections has a unique
  // eqClass[0] below eqClassBase.
  SmallVector<InputSection *, 0> sections;
  uint32_t eqClassBase = 0;

  // Relocations of sections whose tables are not ELF64LE RELA read in place,
  // decoded once by run() for the many comparisons.
  DenseMap<const InputSection *, ArrayRef<Elf_Rela>> decodedRelas;
  SmallVector<SmallVector<Elf_Rela, 0>, 0> decodedStorage;

  // An edge is a relocation that refers to a candidate, recorded as the
  // target's index. Each chunk of candidates has one buffer for the edges of
  // its sections; edgeEnd[i] is where the edges of candidate i end in it.
  SmallVector<SmallVector<uint32_t, 0>, 0> chunkEdges;
  SmallVector<uint32_t, 0> edgeEnd;

  // The candidates, each equivalence class consecutive and in input order.
  SmallVector<uint32_t, 0> order;
  // Per candidate: its class, which is the position in `order` of the class's
  // first member.
  SmallVector<uint32_t, 0> classes;
  // The classes with more than one member. A class with one member cannot
  // split and is never looked at again.
  SmallVector<Range, 0> ranges;
};
} // namespace

// Returns true if section S is subject of ICF.
static bool isEligible(InputSection *s) {
  if (!s->isLive() || s->keepUnique || !(s->flags & SHF_ALLOC))
    return false;

  // Don't merge writable sections. .data.rel.ro sections are marked as writable
  // but are semantically read-only.
  if ((s->flags & SHF_WRITE) && s->name() != ".data.rel.ro" &&
      !s->name().starts_with(".data.rel.ro."))
    return false;

  // SHF_LINK_ORDER sections are ICF'd as a unit with their dependent sections,
  // so we don't consider them for ICF individually.
  if (s->flags & SHF_LINK_ORDER)
    return false;

  // Don't merge synthetic sections as their Data member is not valid and empty.
  // The Data member needs to be valid for ICF as it is used by ICF to determine
  // the equality of section contents.
  if (isa<SyntheticSection>(s))
    return false;

  // .init and .fini contains instructions that must be executed to initialize
  // and finalize the process. They cannot and should not be merged.
  if (s->name() == ".init" || s->name() == ".fini")
    return false;

  // A user program may enumerate sections named with a C identifier using
  // __start_* and __stop_* symbols. We cannot ICF any such sections because
  // that could change program semantics.
  if (isValidCIdentifier(s->name()))
    return false;

  return true;
}

// Propagation mixes a self-referencing section's hash with itself, so mix(h, h)
// must not be a constant.
static uint64_t mix(uint64_t h, uint64_t v) {
  return (h + v) * 0x9e3779b97f4a7c15;
}

// A hash of what is cheap to read: the size, the flags and the first bytes of
// a section. Identical sections agree on it.
static uint64_t hashSample(const InputSection &s) {
  ArrayRef<uint8_t> data = s.content();
  uint64_t h = data.data() ? xxh3_64bits(data.take_front(128)) : 0;
  return mix(mix(h, data.size()), s.flags);
}

// Different symbols compare equal only if both values are final: not a linker
// script placeholder (assigned later) and not preemptible.
static Defined *getComparableDef(Symbol &sym) {
  auto *d = dyn_cast<Defined>(&sym);
  return d && !d->scriptDefined && !d->isPreemptible ? d : nullptr;
}

// A section symbol's addend is not validated until getSymVA. Return nullopt
// to conservatively disable folding for such an out-of-range offset.
static std::optional<uint64_t> getMergeOffset(const Defined &d,
                                              uint64_t addend) {
  auto &ms = cast<MergeInputSection>(*d.section);
  if (!d.isSection())
    return ms.getOffset(d.value) + addend;
  if (addend >= ms.content().size())
    return std::nullopt;
  return ms.getOffset(addend);
}

// Compare two lists of relocations.
bool ICF::constantEq(const InputSection *secA, ArrayRef<Elf_Rela> ra,
                     const InputSection *secB, ArrayRef<Elf_Rela> rb) {
  if (ra.size() != rb.size())
    return false;
  auto rai = ra.begin(), rae = ra.end(), rbi = rb.begin();
  for (; rai != rae; ++rai, ++rbi) {
    if (rai->r_offset != rbi->r_offset ||
        rai->getType(ctx.arg.isMips64EL) != rbi->getType(ctx.arg.isMips64EL))
      return false;

    uint64_t addA = rai->r_addend;
    uint64_t addB = rbi->r_addend;

    Symbol &sa = secA->file->getRelocTargetSym(*rai);
    Symbol &sb = secB->file->getRelocTargetSym(*rbi);
    if (&sa == &sb && addA == addB)
      continue;

    Defined *da = getComparableDef(sa), *db = getComparableDef(sb);
    if (!da || !db)
      return false;

    // Relocations referring to absolute symbols are constant-equal if their
    // values are equal.
    if (!da->section && !db->section && da->value + addA == db->value + addB)
      continue;
    if (!da->section || !db->section)
      return false;

    if (da->section->kind() != db->section->kind())
      return false;

    // Relocations referring to direct sections are constant-equal if their
    // section offsets are equal and the sections can be equal: two candidates
    // can (equalsVariable() compares their classes), any other section is
    // only equal to itself, and one without a class to nothing.
    if (da->section->isDirectToOS()) {
      if (da->value + addA != db->value + addB)
        return false;
      uint32_t classA = da->section->eqClass[0];
      uint32_t classB = db->section->eqClass[0];
      if (classA >= eqClassBase && classB >= eqClassBase)
        continue;
      if (classA != classB || classA == 0)
        return false;
      continue;
    }

    // Relocations referring to MergeInputSections are constant-equal if their
    // offsets in the output section are equal.
    auto *x = dyn_cast<MergeInputSection>(da->section);
    if (!x)
      return false;
    auto *y = cast<MergeInputSection>(db->section);
    if (x->mergedSec != y->mergedSec)
      return false;

    auto offA = getMergeOffset(*da, getAddend(ctx, *secA, *rai));
    if (!offA || offA != getMergeOffset(*db, getAddend(ctx, *secB, *rbi)))
      return false;
  }

  return true;
}

// Hash what constantEq compares, plus the class of a non-candidate target,
// which never changes. Candidate targets are recorded as edges instead.
void ICF::hashRelocs(const InputSection &sec, ArrayRef<Elf_Rela> rels,
                     uint64_t &h, SmallVectorImpl<uint32_t> &edges) {
  for (const Elf_Rela &rel : rels) {
    h = mix(h, rel.r_offset);
    h = mix(h, rel.getType(ctx.arg.isMips64EL));
    uint64_t addend = rel.r_addend;
    Symbol &sym = sec.file->getRelocTargetSym(rel);
    Defined *d = getComparableDef(sym);
    if (!d) {
      h = mix(h, xxh3_64bits(sym.getName()));
      h = mix(h, addend);
      continue;
    }
    if (isa_and_nonnull<MergeInputSection>(d->section)) {
      h = mix(h, getMergeOffset(*d, getAddend(ctx, sec, rel)).value_or(-1));
      continue;
    }
    h = mix(h, d->value + addend);
    InputSection *is = d->section;
    if (!is || !is->isDirectToOS())
      continue;
    // A candidate's eqClass[0] - eqClassBase is its index in sections.
    if (is->eqClass[0] >= eqClassBase)
      edges.push_back(is->eqClass[0] - eqClassBase);
    else
      h = mix(h, is->eqClass[0]);
  }
}

ArrayRef<Elf_Rela> ICF::getRelas(const InputSection *s) const {
  if (!decodedRelas.empty())
    if (auto it = decodedRelas.find(s); it != decodedRelas.end())
      return it->second;
  SmallVector<Elf_Rela, 0> unused;
  return s->relas(unused);
}

// Compare "non-moving" part of two InputSections, namely everything
// except the classes of the candidates that their relocations refer to.
bool ICF::equalsConstant(uint32_t ia, uint32_t ib) {
  const InputSection *a = sections[ia], *b = sections[ib];
  if (a->flags != b->flags || a->content() != b->content())
    return false;

  // If two sections have different output sections, we cannot merge them.
  assert(a->getParent() && b->getParent());
  if (a->getParent() != b->getParent())
    return false;

  // A REL addend is in the contents and a RELA one is not, so equal contents
  // do not mean equal addends.
  ArrayRef<Elf_Rela> ra = getRelas(a), rb = getRelas(b);
  if (a->implicitAddends != b->implicitAddends && !ra.empty() && !rb.empty())
    return false;
  return constantEq(a, ra, b, rb);
}

// Compare "moving" part of two InputSections that are equal in terms of
// equalsConstant(): the classes of the candidates that their relocations
// refer to. Their edges are then the same relocations.
bool ICF::equalsVariable(uint32_t a, uint32_t b) {
  ArrayRef<uint32_t> ea = edgesOf(a), eb = edgesOf(b);
  assert(ea.size() == eb.size());
  return std::equal(
      ea.begin(), ea.end(), eb.begin(),
      [&](uint32_t x, uint32_t y) { return classes[x] == classes[y]; });
}

// Split every class in `ranges` into the classes of `eq`, each in the order it
// had: the members equal to the first one, then the same for the rest. Returns
// true if a class was split.
bool ICF::segregate(EqualsFn eq) {
  constexpr size_t rangesPerTask = 256;
  struct Task {
    // What the task's classes became: those with more than one member, and
    // those that no longer start where their old class started.
    SmallVector<Range, 0> ranges, moved;
  };
  size_t numTasks = divideCeil(ranges.size(), rangesPerTask);
  SmallVector<Task, 0> tasks(numTasks);
  parallelFor(0, numTasks, [&](size_t t) {
    SmallVector<uint32_t, 0> rest;
    for (Range r :
         ArrayRef(ranges).slice(t * rangesPerTask).take_front(rangesPerTask)) {
      // This is quadratic in the worst case, but the number of distinct
      // sections in a class is usually very small.
      for (uint32_t oldBegin = r.begin; r.begin != r.end;) {
        uint32_t first = order[r.begin], mid = r.begin + 1;
        rest.clear();
        for (uint32_t i = mid; i != r.end; ++i) {
          if ((this->*eq)(first, order[i]))
            order[mid++] = order[i];
          else
            rest.push_back(order[i]);
        }
        llvm::copy(rest, order.begin() + mid);
        if (mid - r.begin > 1)
          tasks[t].ranges.push_back({r.begin, mid});
        if (r.begin != oldBegin)
          tasks[t].moved.push_back({r.begin, mid});
        r.begin = mid;
      }
    }
  });
  // Other threads read `classes` in the loop above, so the new classes are
  // only written now: every comparison of a pass sees the classes of the
  // previous one, whatever the threads do.
  parallelFor(0, numTasks, [&](size_t t) {
    for (Range r : tasks[t].moved)
      for (uint32_t i = r.begin; i != r.end; ++i)
        classes[order[i]] = r.begin;
  });
  ranges.clear();
  bool split = false;
  for (Task &t : tasks) {
    ranges.append(t.ranges.begin(), t.ranges.end());
    split |= !t.moved.empty();
  }
  return split;
}

// The main function of ICF.
void ICF::run() {
  // Two text sections may have identical content and relocations but different
  // LSDA, e.g. the two functions may have catch blocks of different types. If a
  // text section is referenced by a .eh_frame FDE with LSDA, it is not
  // eligible.
  //
  // If two .gcc_except_table have identical semantics (usually identical
  // content with PC-relative encoding), we will lose folding opportunity.
  ctx.in.ehFrame->iterateFDEWithLSDA(
      [](InputSection &s) { s.keepUnique = true; });

  // The candidates are the eligible sections that share a sample hash with
  // another one. Assign a temporary class ID (eqClassBase) to them and unique
  // IDs to all other sections: each belongs to an equivalence class of its own.
  // Use eqClassBase as the base for class IDs.
  //
  // The table has two bits per slot: bit 0 if a section has a sample hash in
  // the slot, bit 1 if two do. Sections with different hashes in one slot
  // become candidates as well, which is harmless.
  ArrayRef<InputSection *> inputs = ctx.inputSections;
  size_t numInputChunks = divideCeil(inputs.size(), chunkSize);
  auto chunkRange = [&](size_t c, size_t total) {
    auto begin = c * chunkSize;
    return std::make_pair(begin, std::min(begin + chunkSize, total));
  };
  eqClassBase = inputs.size() + 1;
  const size_t numSlots = 4 * llvm::bit_ceil(inputs.size() | 1024);
  auto slots = std::make_unique<std::atomic<uint8_t>[]>(numSlots / 4);
  const auto relaxed = std::memory_order_relaxed;
  parallelFor(0, numInputChunks, [&](size_t c) {
    auto [begin, end] = chunkRange(c, inputs.size());
    for (size_t i = begin; i != end; ++i) {
      InputSection *s = inputs[i];
      if (!s->isDirectToOS())
        continue;
      if (!isEligible(s)) {
        s->eqClass[0] = s->eqClass[1] = i + 1;
        continue;
      }
      uint64_t h = hashSample(*s);
      uint32_t slot = (h ^ h >> 32) & (numSlots - 1), shift = slot % 4 * 2;
      std::atomic<uint8_t> &bits = slots[slot / 4];
      if (!(bits.load(relaxed) >> shift & 2) &&
          (bits.fetch_or(1 << shift, relaxed) >> shift & 1))
        bits.fetch_or(2 << shift, relaxed);
      s->eqClass[0] = eqClassBase;
      s->eqClass[1] = slot;
    }
  });
  SmallVector<uint32_t, 0> firstIdx(numInputChunks);
  parallelFor(0, numInputChunks, [&](size_t c) {
    auto [begin, end] = chunkRange(c, inputs.size());
    uint32_t n = 0;
    for (size_t i = begin; i != end; ++i) {
      InputSection *s = inputs[i];
      if (!s->isDirectToOS() || s->eqClass[0] != eqClassBase)
        continue;
      uint32_t slot = s->eqClass[1];
      if (slots[slot / 4].load(relaxed) >> slot % 4 * 2 & 2)
        ++n;
      else
        s->eqClass[0] = s->eqClass[1] = i + 1;
    }
    // Temporarily store the number of sections per chunk.
    firstIdx[c] = n;
  });

  // Compute the total number of candidates and each chunk's left index.
  size_t numSections = 0;
  for (size_t c = 0; c != numInputChunks; ++c) {
    auto n = std::exchange(firstIdx[c], numSections);
    numSections += n;
  }
  sections.resize_for_overwrite(numSections);
  // Update temporary class ID above the unique IDs so that hashRelocs() can
  // tell them apart.
  assert(uint64_t(eqClassBase) + numSections <= UINT32_MAX);
  parallelFor(0, numInputChunks, [&](size_t c) {
    auto [begin, end] = chunkRange(c, inputs.size());
    auto idx = firstIdx[c];
    for (size_t i = begin; i != end; ++i) {
      InputSection *s = inputs[i];
      if (s->isDirectToOS() && s->eqClass[0] == eqClassBase) {
        s->eqClass[0] += idx;
        sections[idx++] = s;
      }
    }
  });

  // Hash sections in chunks, recording the edges.
  size_t numChunks = divideCeil(numSections, chunkSize);
  SmallVector<uint64_t, 0> hashes(numSections, llvm::for_overwrite);
  edgeEnd.resize_for_overwrite(numSections);
  chunkEdges.resize(numChunks);
  SmallVector<
      SmallVector<std::pair<const InputSection *, SmallVector<Elf_Rela, 0>>, 0>,
      0>
      chunkDecoded(numChunks);
  parallelFor(0, numChunks, [&](size_t c) {
    SmallVectorImpl<uint32_t> &edges = chunkEdges[c];
    auto [begin, end] = chunkRange(c, numSections);
    for (size_t i = begin; i != end; ++i) {
      InputSection *s = sections[i];
      uint64_t h = xxh3_64bits(s->content());
      SmallVector<Elf_Rela, 0> storage;
      ArrayRef<Elf_Rela> rels = s->relas(storage);
      hashRelocs(*s, rels, h, edges);
      if (!storage.empty())
        chunkDecoded[c].emplace_back(s, std::move(storage));
      hashes[i] = h;
      edgeEnd[i] = edges.size();
    }
  });
  for (auto &decoded : chunkDecoded)
    for (auto &[s, rels] : decoded) {
      decodedRelas[s] = rels;
      decodedStorage.push_back(std::move(rels));
    }

  // Propagate hashes over edges for 7 rounds. Each round saves up to one
  // segregate() pass. 7 is empirical: even Chromium then needs just two passes.
  SmallVector<uint64_t, 0> nextHashes(numSections, llvm::for_overwrite);
  for (int round = 7; round--;) {
    parallelFor(0, numChunks, [&](size_t c) {
      ArrayRef<uint32_t> edges = chunkEdges[c];
      auto [begin, end] = chunkRange(c, numSections);
      size_t j = 0;
      for (size_t i = begin; i != end; ++i) {
        uint64_t h = hashes[i];
        for (size_t e = edgeEnd[i]; j != e; ++j)
          h = mix(h, hashes[edges[j]]);
        nextHashes[i] = h;
      }
    });
    std::swap(hashes, nextHashes);
  }

  // Order the candidates by (hash, index), so that those with the same hash
  // are consecutive and in input order. They make the initial classes.
  SmallVector<uint64_t, 0> keys(numSections, llvm::for_overwrite);
  parallelFor(0, numSections, [&](size_t i) {
    // mix()'s low bits depend only on the inputs' low bits. Fold the high half.
    uint32_t h = hashes[i] ^ hashes[i] >> 32;
    keys[i] = uint64_t(h) << 32 | i;
  });
  parallelSort(keys.begin(), keys.end());
  // No class spans two values of the hash's top byte, so the classes can be
  // formed for each value in parallel.
  constexpr size_t numBuckets = 256;
  order.resize_for_overwrite(numSections);
  classes.resize_for_overwrite(numSections);
  SmallVector<Range, 0> bucketRanges[numBuckets];
  parallelFor(0, numBuckets, [&](size_t b) {
    auto bound = [&](uint64_t bucket) -> uint32_t {
      return bucket == numBuckets
                 ? numSections
                 : llvm::lower_bound(keys, bucket << 56) - keys.begin();
    };
    for (uint32_t i = bound(b), end = bound(b + 1), j; i != end; i = j) {
      for (j = i; j != end && keys[j] >> 32 == keys[i] >> 32; ++j) {
        order[j] = uint32_t(keys[j]);
        classes[order[j]] = i;
      }
      if (j - i > 1)
        bucketRanges[b].push_back({i, j});
    }
  });
  for (SmallVector<Range, 0> &v : bucketRanges)
    ranges.append(v.begin(), v.end());

  // Split the classes by comparing static contents, and then by comparing the
  // classes of relocation targets until convergence is obtained: a split may
  // make two relocations that referred to one class refer to two.
  segregate(&ICF::equalsConstant);
  int cnt = 2;
  while (segregate(&ICF::equalsVariable))
    ++cnt;

  Log(ctx) << "ICF needed " << cnt << " iterations";

  // Merge sections by the equivalence class.
  parallelFor(0, ranges.size(), [&](size_t i) {
    InputSection *kept = sections[order[ranges[i].begin]];
    for (uint32_t j = ranges[i].begin + 1; j != ranges[i].end; ++j) {
      InputSection *s = sections[order[j]];
      kept->replace(s);

      // At this point we know sections merged are fully identical and hence
      // we want to remove duplicate implicit dependencies such as link order
      // and relocation sections.
      for (InputSection *isec : s->dependentSections())
        isec->markDead();
    }
  });

  // Switch the active member from eqClass to outSecOff.
  parallelForEach(ctx.inputSections, [](InputSection *sec) {
    if (!sec->folded)
      sec->outSecOff = 0;
  });

  // Print classes in input order, independent of the hash.
  if (ctx.arg.printIcfSections) {
    DenseMap<InputSection *, SmallVector<InputSection *, 0>> folded;
    for (InputSection *sec : ctx.inputSections)
      if (sec->folded)
        folded[sec->keptSec].push_back(sec);
    for (InputSection *sec : ctx.inputSections) {
      auto it = folded.find(sec);
      if (it == folded.end())
        continue;
      Msg(ctx) << "selected section " << sec;
      for (InputSection *s : it->second)
        Msg(ctx) << "  removing identical section " << s;
    }
  }

  // Change Defined symbol's section field to the canonical one.
  auto fold = [](Symbol *sym) {
    if (auto *d = dyn_cast<Defined>(sym))
      if (d->section && d->section->folded) {
        d->section = d->section->keptSec;
        d->folded = true;
      }
  };
  parallelForEach(ctx.symtab->getSymbols(), fold);
  parallelForEach(ctx.objectFiles, [&](ELFFileBase *file) {
    for (Symbol *sym : file->getLocalSymbols())
      fold(sym);
  });

  // InputSectionDescription::sections is populated by processSectionCommands().
  // ICF may fold some input sections assigned to output sections. Remove them.
  for (SectionCommand *cmd : ctx.script->sectionCommands)
    if (auto *osd = dyn_cast<OutputDesc>(cmd))
      for (SectionCommand *subCmd : osd->osec.commands)
        if (auto *isd = dyn_cast<InputSectionDescription>(subCmd))
          llvm::erase_if(isd->sections,
                         [](InputSection *isec) { return !isec->isLive(); });
}

// ICF entry point function.
void elf::doIcf(Ctx &ctx) {
  llvm::TimeTraceScope timeScope("ICF");
  ICF(ctx).run();
}
