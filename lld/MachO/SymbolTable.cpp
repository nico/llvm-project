//===- SymbolTable.cpp ----------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "SymbolTable.h"
#include "ConcatOutputSection.h"
#include "Config.h"
#include "InputFiles.h"
#include "InputSection.h"
#include "Symbols.h"
#include "SyntheticSections.h"
#include "lld/Common/ErrorHandler.h"
#include "lld/Common/Memory.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/TimeProfiler.h"
#include <numeric>

using namespace llvm;
using namespace lld;
using namespace lld::macho;

Symbol *SymbolTable::find(CachedHashStringRef cachedName) {
  const Shard &shard = shardFor(cachedName);
  auto it = shard.map.find(cachedName);
  return it == shard.map.end() ? nullptr : it->second;
}

void SymbolTable::setCurrentEvent(size_t shard, EventKey key) {
  shards[shard].currentEvent = key;
}

SymbolTable::EventKey SymbolTable::nextKey(Shard &shard) {
  if (shard.currentEvent)
    return shard.currentEvent;
  return makeEventKey(batch, 0, driverCounter++);
}

std::pair<Symbol *, bool> SymbolTable::insert(CachedHashStringRef name,
                                              const InputFile *file) {
  Shard &shard = shardFor(name);
  auto p = shard.map.insert({name, nullptr});

  Symbol *sym;
  if (!p.second) {
    // Name already present in the symbol table.
    sym = p.first->second;
  } else {
    // Name is a new symbol.
    sym = reinterpret_cast<Symbol *>(makeThreadLocal<SymbolUnion>());
    if (shard.currentEvent) {
      shard.pending.push_back({shard.currentEvent, sym});
    } else {
      symVectorKeys.push_back(nextKey(shard));
      symVector.push_back(sym);
    }
    p.first->second = sym;
  }

  sym->isUsedInRegularObj |= !file || isa<ObjFile>(file);
  return {sym, p.second};
}

void SymbolTable::endBatch() {
  TimeTraceScope timeScope("Merge batch symbols");
  // Collect what the batch added and sort it.
  std::vector<std::pair<EventKey, Symbol *>> added;
  for (Shard &shard : shards) {
    added.insert(added.end(), shard.pending.begin(), shard.pending.end());
    shard.pending.clear();
  }
  parallelSort(added, llvm::less_first());

  // Keys only grow from one batch to the next and in between, so normally it
  // all just goes at the end. Merge if not.
  size_t oldSize = symVector.size();
  symVectorKeys.reserve(oldSize + added.size());
  symVector.reserve(oldSize + added.size());
  for (const auto &[key, sym] : added) {
    symVectorKeys.push_back(key);
    symVector.push_back(sym);
  }
  if (oldSize && !added.empty() && added.front().first < symVectorKeys[oldSize - 1]) {
    std::vector<size_t> order(symVector.size());
    std::iota(order.begin(), order.end(), 0);
    std::inplace_merge(order.begin(), order.begin() + oldSize, order.end(),
                       [&](size_t a, size_t b) {
                         return symVectorKeys[a] < symVectorKeys[b];
                       });
    std::vector<Symbol *> syms(symVector.size());
    std::vector<EventKey> keys(symVector.size());
    for (size_t i = 0; i < order.size(); ++i) {
      syms[i] = symVector[order[i]];
      keys[i] = symVectorKeys[order[i]];
    }
    symVector = std::move(syms);
    symVectorKeys = std::move(keys);
  }
  ++batch;
}

// Move local symbols at \p fromOff in \p fromIsec into \p toIsec, unless that
// symbol is \p skip, in which case we just remove it.
static void transplantSymbolsAtOffset(InputSection *fromIsec,
                                      InputSection *toIsec, Defined *skip,
                                      uint64_t fromOff, uint64_t toOff) {
  // Ensure the symbols will still be in address order after our insertions.
  auto symSucceedsOff = [](uint64_t off, const Symbol *s) {
    return cast<Defined>(s)->value > off;
  };
  assert(std::is_partitioned(toIsec->symbols.begin(), toIsec->symbols.end(),
                             [symSucceedsOff, toOff](const Symbol *s) {
                               return !symSucceedsOff(toOff, s);
                             }) &&
         "Symbols in toIsec must be partitioned by toOff.");
  auto insertIt = llvm::upper_bound(toIsec->symbols, toOff, symSucceedsOff);
  llvm::erase_if(fromIsec->symbols, [&](Symbol *s) {
    auto *d = cast<Defined>(s);
    if (d == skip)
      return true;
    if (d->value != fromOff || d->isExternal())
      return false;

    // This repeated insertion will be quadratic unless insertIt is the end
    // iterator. However, that is typically the case for files that have
    // .subsections_via_symbols set.
    insertIt = toIsec->symbols.insert(insertIt, d);
    d->originalIsec = toIsec;
    d->value = toOff;
    // We don't want to have more than one unwindEntry at a given address, so
    // drop the redundant ones. We can safely drop the unwindEntries of the
    // symbols in fromIsec since we will be adding another unwindEntry as we
    // finish parsing toIsec's file. (We can assume that toIsec has its own
    // unwindEntry because of the ODR.)
    d->originalUnwindEntry = nullptr;
    return true;
  });
}

Defined *SymbolTable::addDefined(CachedHashStringRef hashedName,
                                 InputFile *file, InputSection *isec,
                                 uint64_t value, uint64_t size, bool isWeakDef,
                                 bool isPrivateExtern,
                                 bool isReferencedDynamically, bool noDeadStrip,
                                 bool isWeakDefCanBeHidden, bool isCold,
                                 Symbol *known) {
  StringRef name = hashedName.val();
  Shard &shard = shardFor(hashedName);
  bool overridesWeakDef = false;
  Symbol *s;
  bool wasInserted;
  if (known) {
    s = known;
    s->isUsedInRegularObj |= !file || isa<ObjFile>(file);
    wasInserted = false;
  } else {
    std::tie(s, wasInserted) = insert(hashedName, file);
  }

  assert(!file || !isa<BitcodeFile>(file) || !isec);

  if (!wasInserted) {
    if (auto *defined = dyn_cast<Defined>(s)) {
      if (isWeakDef) {
        // See further comment in createDefined() in InputFiles.cpp
        if (defined->isWeakDef()) {
          defined->privateExtern &= isPrivateExtern;
          defined->weakDefCanBeHidden &= isWeakDefCanBeHidden;
          defined->referencedDynamically |= isReferencedDynamically;
          defined->noDeadStrip |= noDeadStrip;
          // If either weak definition is cold, the merged symbol is cold.
          // This matches the behavior of both ld-prime and ld64.
          defined->cold |= isCold;
        }
        if (auto concatIsec = dyn_cast_or_null<ConcatInputSection>(isec)) {
          // Any local symbols that alias the coalesced symbol should be moved
          // into the prevailing section. Note that we have sorted the symbols
          // in ObjFile::parseSymbols() such that extern weak symbols appear
          // last, so we don't need to worry about subsequent symbols being
          // added to an already-coalesced section.
          transplantSymbols(shard, concatIsec, defined->isec(),
                            /*skip=*/nullptr, value, defined->value);
        }
        return defined;
      }

      if (defined->isWeakDef()) {
        if (auto concatIsec =
                dyn_cast_or_null<ConcatInputSection>(defined->isec())) {
          transplantSymbols(shard, concatIsec, isec, defined, defined->value,
                            value);
        }
      } else {
        shard.dupSymDiags.push_back({nextKey(shard), defined->getFile(),
                                     defined->originalIsec, defined->value,
                                     file, isec, value, defined});
        // The symbol is about to become the new definition's, so the deferred
        // registration will not add it to the old section. See Transplant.
        if (parallelReplay && defined->originalIsec)
          shard.transplants.push_back({nextKey(shard), defined->originalIsec,
                                       /*toIsec=*/nullptr, defined,
                                       /*fromOff=*/0, /*toOff=*/0,
                                       /*duplicate=*/true});
      }

    } else if (auto *dysym = dyn_cast<DylibSymbol>(s)) {
      overridesWeakDef = !isWeakDef && dysym->isWeakDef();
      dysym->unreference();
    } else if (auto *undef = dyn_cast<Undefined>(s)) {
      if (undef->wasBitcodeSymbol) {
        auto objFile = dyn_cast<ObjFile>(file);
        if (!objFile) {
          // The file must be a native object file, as opposed to potentially
          // being another bitcode file. A situation arises when some symbols
          // are defined thru `module asm` and thus they are not present in the
          // bitcode's symbol table. Consider bitcode modules `A`, `B`, and `C`.
          // LTO compiles only `A` and `C`, since there's no explicit symbol
          // reference to `B` other than a symbol from `A` via `module asm`.
          // After LTO is finished, the missing symbol now appears in the
          // resulting object file for `A`, which  prematurely resolves another
          // prevailing symbol with `B` that hasn't been compiled, instead of
          // the resulting object for `C`. Consequently, an incorrect
          // relocation is generated for the prevailing symbol.
          assert(isa<BitcodeFile>(file) && "Bitcode file is expected.");
          std::string message =
              "The pending prevailing symbol(" + name.str() +
              ") in the bitcode file(" + toString(undef->getFile()) +
              ") is overridden by a non-native object (from bitcode): " +
              toString(file);
          error(message);
        } else if (!objFile->builtFromBitcode) {
          // Ideally, this should be an object file compiled from a bitcode
          // file. However, this might not hold true if a LC linker option is
          // used. In case LTO internalizes a prevailing hidden weak symbol,
          // there's a situation where an unresolved prevailing symbol might be
          // linked with the corresponding one from a native library, which is
          // loaded later after LTO. Although this could potentially result in
          // an ODR violation, we choose to permit this scenario as a warning.
          std::string message = "The pending prevailing symbol(" + name.str() +
                                ") in the bitcode file(" +
                                toString(undef->getFile()) +
                                ") is overridden by a post-processed native "
                                "object (from native archive): " +
                                toString(file);
          warn(message);
        } else {
          // Preserve the original bitcode file name (instead of using the
          // object file name).
          file = undef->getFile();
        }
      }
    }
    // Defined symbols take priority over other types of symbols, so in case
    // of a name conflict, we fall through to the replaceSymbol() call below.
  }

  // With -flat_namespace, all extern symbols in dylibs are interposable.
  bool interposable = ((config->namespaceKind == NamespaceKind::flat &&
                        config->outputType != MachO::MH_EXECUTE) ||
                       config->interposable) &&
                      !isPrivateExtern;
  Defined *defined = replaceSymbol<Defined>(
      s, name, file, isec, value, size, isWeakDef, /*isExternal=*/true,
      isPrivateExtern, /*includeInSymtab=*/true, isReferencedDynamically,
      noDeadStrip, overridesWeakDef, isWeakDefCanBeHidden, interposable,
      isCold);
  return defined;
}

Defined *SymbolTable::aliasDefined(Defined *src, StringRef target,
                                   InputFile *newFile, bool makePrivateExtern) {
  bool isPrivateExtern = makePrivateExtern || src->privateExtern;
  return addDefined(target, newFile, src->isec(), src->value, src->size,
                    src->isWeakDef(), isPrivateExtern,
                    src->referencedDynamically, src->noDeadStrip,
                    src->weakDefCanBeHidden, src->cold);
}

Symbol *SymbolTable::addUndefined(CachedHashStringRef name, InputFile *file,
                                  bool isWeakRef) {
  auto [s, wasInserted] = insert(name, file);

  RefState refState = isWeakRef ? RefState::Weak : RefState::Strong;

  if (wasInserted)
    replaceSymbol<Undefined>(s, name.val(), file, refState,
                             /*wasBitcodeSymbol=*/false);
  else if (auto *lazy = dyn_cast<LazyArchive>(s))
    fetchMember(shardFor(name), lazy->getFile(), lazy->getSym());
  else if (isa<LazyObject>(s))
    extractFile(shardFor(name), *s->getFile(), s->getName());
  else if (auto *dynsym = dyn_cast<DylibSymbol>(s))
    dynsym->reference(refState);
  else if (auto *undefined = dyn_cast<Undefined>(s))
    undefined->refState = std::max(undefined->refState, refState);
  return s;
}

Symbol *SymbolTable::addCommon(CachedHashStringRef name, InputFile *file,
                               uint64_t size, uint32_t align,
                               bool isPrivateExtern) {
  auto [s, wasInserted] = insert(name, file);

  if (!wasInserted) {
    if (auto *common = dyn_cast<CommonSymbol>(s)) {
      if (size < common->size)
        return s;
    } else if (isa<Defined>(s)) {
      return s;
    }
    // Common symbols take priority over all non-Defined symbols, so in case of
    // a name conflict, we fall through to the replaceSymbol() call below.
  }

  replaceSymbol<CommonSymbol>(s, name.val(), file, size, align,
                              isPrivateExtern);
  return s;
}

Symbol *SymbolTable::addDylib(CachedHashStringRef name, DylibFile *file,
                              bool isWeakDef, bool isTlv) {
  auto [s, wasInserted] = insert(name, file);

  RefState refState = RefState::Unreferenced;
  if (!wasInserted) {
    if (auto *defined = dyn_cast<Defined>(s)) {
      if (isWeakDef && !defined->isWeakDef())
        defined->overridesWeakDef = true;
    } else if (auto *undefined = dyn_cast<Undefined>(s)) {
      refState = undefined->refState;
    } else if (auto *dysym = dyn_cast<DylibSymbol>(s)) {
      refState = dysym->getRefState();
    }
  }

  bool isDynamicLookup = file == nullptr;
  if (wasInserted || isa<Undefined>(s) ||
      (isa<DylibSymbol>(s) &&
       ((!isWeakDef && s->isWeakDef()) ||
        (!isDynamicLookup && cast<DylibSymbol>(s)->isDynamicLookup())))) {
    if (auto *dynsym = dyn_cast<DylibSymbol>(s))
      dynsym->unreference();
    replaceSymbol<DylibSymbol>(s, file, name.val(), isWeakDef, refState,
                               isTlv);
  }

  return s;
}

Symbol *SymbolTable::addDynamicLookup(StringRef name) {
  return addDylib(name, /*file=*/nullptr, /*isWeakDef=*/false, /*isTlv=*/false);
}

Symbol *SymbolTable::addLazyArchive(StringRef name, ArchiveFile *file,
                                    const object::Archive::Symbol &sym) {
  CachedHashStringRef hashedName(name);
  auto [s, wasInserted] = insert(hashedName, file);

  if (wasInserted) {
    replaceSymbol<LazyArchive>(s, file, sym);
  } else if (isa<Undefined>(s)) {
    if (!s->hasPendingDefinition)
      fetchMember(shardFor(hashedName), file, sym);
  } else if (auto *dysym = dyn_cast<DylibSymbol>(s)) {
    if (dysym->isWeakDef()) {
      if (dysym->getRefState() != RefState::Unreferenced)
        fetchMember(shardFor(hashedName), file, sym);
      else
        replaceSymbol<LazyArchive>(s, file, sym);
    }
  }
  return s;
}

Symbol *SymbolTable::addLazyObject(CachedHashStringRef name, InputFile &file) {
  auto [s, wasInserted] = insert(name, &file);

  if (wasInserted) {
    replaceSymbol<LazyObject>(s, file, name.val());
  } else if (isa<Undefined>(s)) {
    // If a file that is already in the link defines this, wait for that one
    // rather than pulling in a second definition of the same name. Otherwise
    // pull this file in, and note that it will define the symbol once parsed.
    if (!s->hasPendingDefinition) {
      extractFile(shardFor(name), file, name.val());
      s->hasPendingDefinition = true;
    }
  } else if (auto *dysym = dyn_cast<DylibSymbol>(s)) {
    if (dysym->isWeakDef()) {
      if (dysym->getRefState() != RefState::Unreferenced)
        extractFile(shardFor(name), file, name.val());
      else
        replaceSymbol<LazyObject>(s, file, name.val());
    }
  }
  return s;
}

void SymbolTable::extractFile(Shard &shard, InputFile &file, StringRef reason) {
  if (!parallelReplay) {
    extract(file, reason);
    return;
  }
  // Recorded for every reference, not just the first: the earliest one, by
  // key, is the one that gets reported as the reason.
  if (file.lazy)
    shard.extractions.push_back({nextKey(shard), &file, reason});
}

void SymbolTable::fetchMember(Shard &shard, ArchiveFile *file,
                              const object::Archive::Symbol &sym) {
  if (!parallelReplay) {
    file->fetch(sym);
    return;
  }
  shard.fetches.push_back({nextKey(shard), file, sym});
}

void SymbolTable::transplantSymbols(Shard &shard, InputSection *fromIsec,
                                    InputSection *toIsec, Defined *skip,
                                    uint64_t fromOff, uint64_t toOff) {
  if (!parallelReplay) {
    cast<ConcatInputSection>(fromIsec)->wasCoalesced = true;
    if (toIsec)
      transplantSymbolsAtOffset(fromIsec, toIsec, skip, fromOff, toOff);
    return;
  }
  shard.transplants.push_back(
      {nextKey(shard), fromIsec, toIsec, skip, fromOff, toOff});
}

void SymbolTable::beginParallelReplay() {
  assert(!parallelReplay);
  parallelReplay = true;
  Defined::deferIsecRegistration = true;
}

std::vector<SymbolTable::Transplant> SymbolTable::takeTransplants() {
  std::vector<Transplant> transplants;
  for (Shard &shard : shards) {
    transplants.insert(transplants.end(), shard.transplants.begin(),
                       shard.transplants.end());
    shard.transplants.clear();
  }
  parallelSort(transplants, [](const Transplant &a, const Transplant &b) {
    return a.key < b.key;
  });
  return transplants;
}

void SymbolTable::applyTransplant(const Transplant &t) {
  if (t.duplicate) {
    auto &syms = t.fromIsec->symbols;
    if (!llvm::is_contained(syms, t.skip))
      syms.insert(llvm::upper_bound(syms, t.skip->value,
                                    [](uint64_t value, const Defined *d) {
                                      return value < d->value;
                                    }),
                  t.skip);
    return;
  }
  cast<ConcatInputSection>(t.fromIsec)->wasCoalesced = true;
  if (t.toIsec)
    transplantSymbolsAtOffset(t.fromIsec, t.toIsec, t.skip, t.fromOff,
                              t.toOff);
}

void SymbolTable::finishParallelReplay() {
  assert(parallelReplay);
  parallelReplay = false;
  Defined::deferIsecRegistration = false;

  // The archive members to load, in the order they were asked for.
  // extract() ignores a file that has been extracted already, so a member
  // that several symbols asked for is loaded once, for the first of them.
  std::vector<Extraction> extractions;
  std::vector<Fetch> fetches;
  for (Shard &shard : shards) {
    extractions.insert(extractions.end(), shard.extractions.begin(),
                       shard.extractions.end());
    shard.extractions.clear();
    fetches.insert(fetches.end(), shard.fetches.begin(), shard.fetches.end());
    shard.fetches.clear();
  }
  llvm::sort(extractions, [](const Extraction &a, const Extraction &b) {
    return a.key < b.key;
  });
  llvm::sort(fetches, [](const Fetch &a, const Fetch &b) { return a.key < b.key; });
  size_t fi = 0;
  auto doFetch = [&] {
    const Fetch &f = fetches[fi++];
    f.file->fetch(f.sym, /*deferParse=*/true);
  };
  for (const Extraction &e : extractions) {
    while (fi < fetches.size() && fetches[fi].key < e.key)
      doFetch();
    extract(*e.file, e.reason);
  }
  while (fi < fetches.size())
    doFetch();
}

Defined *SymbolTable::addSynthetic(StringRef name, InputSection *isec,
                                   uint64_t value, bool isPrivateExtern,
                                   bool includeInSymtab,
                                   bool referencedDynamically) {
  assert(!isec || !isec->getFile()); // See makeSyntheticInputSection().
  Defined *s = addDefined(name, /*file=*/nullptr, isec, value, /*size=*/0,
                          /*isWeakDef=*/false, isPrivateExtern,
                          referencedDynamically, /*noDeadStrip=*/false,
                          /*isWeakDefCanBeHidden=*/false);
  s->includeInSymtab = includeInSymtab;
  return s;
}

enum class Boundary {
  Start,
  End,
};

static Defined *createBoundarySymbol(const Undefined &sym) {
  return symtab->addSynthetic(
      sym.getName(), /*isec=*/nullptr, /*value=*/-1, /*isPrivateExtern=*/true,
      /*includeInSymtab=*/false, /*referencedDynamically=*/false);
}

static void handleSectionBoundarySymbol(const Undefined &sym, StringRef segSect,
                                        Boundary which) {
  auto [segName, sectName] = segSect.split('$');

  // Attach the symbol to any InputSection that will end up in the right
  // OutputSection -- it doesn't matter which one we pick.
  // Don't bother looking through inputSections for a matching
  // ConcatInputSection -- we need to create ConcatInputSection for
  // non-existing sections anyways, and that codepath works even if we should
  // already have a ConcatInputSection with the right name.

  OutputSection *osec = nullptr;
  // This looks for __TEXT,__cstring etc.
  for (SyntheticSection *ssec : syntheticSections)
    if (ssec->segname == segName && ssec->name == sectName) {
      osec = ssec->isec->parent;
      break;
    }

  if (!osec) {
    ConcatInputSection *isec = makeSyntheticInputSection(segName, sectName);

    // This runs after markLive() and is only called for Undefineds that are
    // live. Marking the isec live ensures an OutputSection is created that the
    // start/end symbol can refer to.
    assert(sym.isLive());
    assert(isec->live);

    // This runs after gatherInputSections(), so need to explicitly set parent
    // and add to inputSections.
    osec = isec->parent = ConcatOutputSection::getOrCreateForInput(isec);
    inputSections.push_back(isec);
  }

  if (which == Boundary::Start)
    osec->sectionStartSymbols.push_back(createBoundarySymbol(sym));
  else
    osec->sectionEndSymbols.push_back(createBoundarySymbol(sym));
}

static void handleSegmentBoundarySymbol(const Undefined &sym, StringRef segName,
                                        Boundary which) {
  OutputSegment *seg = getOrCreateOutputSegment(segName);
  if (which == Boundary::Start)
    seg->segmentStartSymbols.push_back(createBoundarySymbol(sym));
  else
    seg->segmentEndSymbols.push_back(createBoundarySymbol(sym));
}

// Try to find a definition for an undefined symbol.
// Returns true if a definition was found and no diagnostics are needed.
static bool recoverFromUndefinedSymbol(const Undefined &sym) {
  // Handle start/end symbols.
  StringRef name = sym.getName();
  if (name.consume_front("section$start$")) {
    handleSectionBoundarySymbol(sym, name, Boundary::Start);
    return true;
  }
  if (name.consume_front("section$end$")) {
    handleSectionBoundarySymbol(sym, name, Boundary::End);
    return true;
  }
  if (name.consume_front("segment$start$")) {
    handleSegmentBoundarySymbol(sym, name, Boundary::Start);
    return true;
  }
  if (name.consume_front("segment$end$")) {
    handleSegmentBoundarySymbol(sym, name, Boundary::End);
    return true;
  }

  // Leave dtrace symbols, since we will handle them when we do the relocation
  if (name.starts_with("___dtrace_"))
    return true;

  // Handle -U.
  if (config->explicitDynamicLookups.contains(sym.getName())) {
    symtab->addDynamicLookup(sym.getName());
    return true;
  }

  // Handle -undefined.
  if (config->undefinedSymbolTreatment ==
          UndefinedSymbolTreatment::dynamic_lookup ||
      config->undefinedSymbolTreatment == UndefinedSymbolTreatment::suppress) {
    symtab->addDynamicLookup(sym.getName());
    return true;
  }

  // We do not return true here, as we still need to print diagnostics.
  if (config->undefinedSymbolTreatment == UndefinedSymbolTreatment::warning)
    symtab->addDynamicLookup(sym.getName());

  return false;
}

namespace {
struct UndefinedDiag {
  struct SectionAndOffset {
    const InputSection *isec;
    uint64_t offset;
  };

  std::vector<SectionAndOffset> codeReferences;
  std::vector<std::string> otherReferences;
};

MapVector<const Undefined *, UndefinedDiag> undefs;
} // namespace

void macho::reportPendingDuplicateSymbols() { symtab->reportDuplicateSymbols(); }

void SymbolTable::reportDuplicateSymbols() {
  std::vector<DuplicateSymbolDiag> dupSymDiags;
  for (Shard &shard : shards) {
    dupSymDiags.insert(dupSymDiags.end(), shard.dupSymDiags.begin(),
                       shard.dupSymDiags.end());
    shard.dupSymDiags.clear();
  }
  llvm::sort(dupSymDiags, [](const DuplicateSymbolDiag &a,
                             const DuplicateSymbolDiag &b) {
    return a.key < b.key;
  });
  for (const auto &duplicate : dupSymDiags) {
    if (!config->deadStripDuplicates || duplicate.sym->isLive()) {
      StringRef name = duplicate.sym->getName();
      std::string srcLoc1 =
          duplicate.isec1
              ? duplicate.isec1->getSourceLocation(duplicate.value1, name)
              : "";
      std::string srcLoc2 =
          duplicate.isec2
              ? duplicate.isec2->getSourceLocation(duplicate.value2, name)
              : "";
      std::string message =
          "duplicate symbol: " + toString(*duplicate.sym) + "\n>>> defined in ";
      if (!srcLoc1.empty())
        message += srcLoc1 + "\n>>>            ";
      message += toString(duplicate.file1) + "\n>>> defined in ";
      if (!srcLoc2.empty())
        message += srcLoc2 + "\n>>>            ";
      error(message + toString(duplicate.file2));
    }
  }
}

// Check whether the definition name def is a mangled function name that matches
// the reference name ref.
static bool canSuggestExternCForCXX(StringRef ref, StringRef def) {
  llvm::ItaniumPartialDemangler d;
  std::string name = def.str();
  if (d.partialDemangle(name.c_str()))
    return false;
  char *buf = d.getFunctionName(nullptr, nullptr);
  if (!buf)
    return false;
  bool ret = ref == buf;
  free(buf);
  return ret;
}

// Suggest an alternative spelling of an "undefined symbol" diagnostic. Returns
// the suggested symbol, which is either in the symbol table, or in the same
// file of sym.
static const Symbol *getAlternativeSpelling(const Undefined &sym,
                                            std::string &preHint,
                                            std::string &postHint) {
  DenseMap<StringRef, const Symbol *> map;
  if (sym.getFile() && sym.getFile()->kind() == InputFile::ObjKind) {
    // Build a map of local defined symbols.
    for (const Symbol *s : sym.getFile()->symbols)
      if (auto *defined = dyn_cast_or_null<Defined>(s))
        if (!defined->isExternal())
          map.try_emplace(s->getName(), s);
  }

  auto suggest = [&](StringRef newName) -> const Symbol * {
    // If defined locally.
    if (const Symbol *s = map.lookup(newName))
      return s;

    // If in the symbol table and not undefined.
    if (const Symbol *s = symtab->find(newName))
      if (!isa<Undefined>(s))
        return s;

    return nullptr;
  };

  // This loop enumerates all strings of Levenshtein distance 1 as typo
  // correction candidates and suggests the one that exists as a non-undefined
  // symbol.
  StringRef name = sym.getName();
  for (size_t i = 0, e = name.size(); i != e + 1; ++i) {
    // Insert a character before name[i].
    std::string newName = (name.substr(0, i) + "0" + name.substr(i)).str();
    for (char c = '0'; c <= 'z'; ++c) {
      newName[i] = c;
      if (const Symbol *s = suggest(newName))
        return s;
    }
    if (i == e)
      break;

    // Substitute name[i].
    newName = std::string(name);
    for (char c = '0'; c <= 'z'; ++c) {
      newName[i] = c;
      if (const Symbol *s = suggest(newName))
        return s;
    }

    // Transpose name[i] and name[i+1]. This is of edit distance 2 but it is
    // common.
    if (i + 1 < e) {
      newName[i] = name[i + 1];
      newName[i + 1] = name[i];
      if (const Symbol *s = suggest(newName))
        return s;
    }

    // Delete name[i].
    newName = (name.substr(0, i) + name.substr(i + 1)).str();
    if (const Symbol *s = suggest(newName))
      return s;
  }

  // Case mismatch, e.g. Foo vs FOO.
  for (auto &it : map)
    if (name.equals_insensitive(it.first))
      return it.second;
  for (Symbol *sym : symtab->getSymbols())
    if (!isa<Undefined>(sym) && name.equals_insensitive(sym->getName()))
      return sym;

  // The reference may be a mangled name while the definition is not. Suggest a
  // missing extern "C".
  if (name.starts_with("__Z")) {
    std::string buf = name.str();
    llvm::ItaniumPartialDemangler d;
    if (!d.partialDemangle(buf.c_str()))
      if (char *buf = d.getFunctionName(nullptr, nullptr)) {
        const Symbol *s = suggest((Twine("_") + buf).str());
        free(buf);
        if (s) {
          preHint = ": extern \"C\" ";
          return s;
        }
      }
  } else {
    StringRef nameWithoutUnderscore = name;
    nameWithoutUnderscore.consume_front("_");
    const Symbol *s = nullptr;
    for (auto &it : map)
      if (canSuggestExternCForCXX(nameWithoutUnderscore, it.first)) {
        s = it.second;
        break;
      }
    if (!s)
      for (Symbol *sym : symtab->getSymbols())
        if (canSuggestExternCForCXX(nameWithoutUnderscore, sym->getName())) {
          s = sym;
          break;
        }
    if (s) {
      preHint = " to declare ";
      postHint = " as extern \"C\"?";
      return s;
    }
  }

  return nullptr;
}

static void reportUndefinedSymbol(const Undefined &sym,
                                  const UndefinedDiag &locations,
                                  bool correctSpelling) {
  std::string message = "undefined symbol";
  if (config->archMultiple)
    message += (" for arch " + getArchitectureName(config->arch())).str();
  message += ": " + toString(sym);

  const size_t maxUndefinedReferences = 3;
  size_t i = 0;
  for (const std::string &loc : locations.otherReferences) {
    if (i >= maxUndefinedReferences)
      break;
    message += "\n>>> referenced by " + loc;
    ++i;
  }

  for (const UndefinedDiag::SectionAndOffset &loc : locations.codeReferences) {
    if (i >= maxUndefinedReferences)
      break;
    message += "\n>>> referenced by ";
    std::string src = loc.isec->getSourceLocation(loc.offset);
    if (!src.empty())
      message += src + "\n>>>               ";
    message += loc.isec->getLocation(loc.offset);
    ++i;
  }

  size_t totalReferences =
      locations.otherReferences.size() + locations.codeReferences.size();
  if (totalReferences > i)
    message +=
        ("\n>>> referenced " + Twine(totalReferences - i) + " more times")
            .str();

  if (correctSpelling) {
    std::string preHint = ": ", postHint;
    if (const Symbol *corrected =
            getAlternativeSpelling(sym, preHint, postHint)) {
      message +=
          "\n>>> did you mean" + preHint + toString(*corrected) + postHint;
      if (corrected->getFile())
        message += "\n>>> defined in: " + toString(corrected->getFile());
    }
  }

  if (config->undefinedSymbolTreatment == UndefinedSymbolTreatment::error)
    error(message);
  else if (config->undefinedSymbolTreatment ==
           UndefinedSymbolTreatment::warning)
    warn(message);
  else
    assert(false && "diagnostics make sense for -undefined error|warning only");
}

void macho::reportPendingUndefinedSymbols() {
  // Enable spell corrector for the first 2 diagnostics.
  for (const auto &[i, undef] : llvm::enumerate(undefs))
    reportUndefinedSymbol(*undef.first, undef.second, i < 2);

  // This function is called multiple times during execution. Clear the printed
  // diagnostics to avoid printing the same things again the next time.
  undefs.clear();
}

void macho::treatUndefinedSymbol(const Undefined &sym, StringRef source) {
  if (recoverFromUndefinedSymbol(sym))
    return;

  undefs[&sym].otherReferences.push_back(source.str());
}

void macho::treatUndefinedSymbol(const Undefined &sym, const InputSection *isec,
                                 uint64_t offset) {
  if (recoverFromUndefinedSymbol(sym))
    return;

  undefs[&sym].codeReferences.push_back({isec, offset});
}

std::unique_ptr<SymbolTable> macho::symtab;
