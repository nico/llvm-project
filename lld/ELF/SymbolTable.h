//===- SymbolTable.h --------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLD_ELF_SYMBOL_TABLE_H
#define LLD_ELF_SYMBOL_TABLE_H

#include "Symbols.h"
#include "llvm/ADT/CachedHashString.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/Threading.h"
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

namespace lld::elf {
struct Ctx;
class InputFile;
class SharedFile;

struct ArmCmseEntryFunction {
  Symbol *acleSeSym;
  Symbol *sym;
};

// SymbolTable is a bucket of all known symbols, including defined,
// undefined, or lazy symbols (the last one is symbols in archive
// files whose archive members are not yet loaded).
//
// We put all symbols of all files to a SymbolTable, and the
// SymbolTable selects the "best" symbols if there are name
// conflicts. For example, obviously, a defined symbol is better than
// an undefined symbol. Or, if there's a conflict between a lazy and a
// undefined, it'll read an archive member to read a real definition
// to replace the lazy symbol. The logic is implemented in the
// add*() functions, which are called by input files as they are parsed. There
// is one add* function per symbol type.
class SymbolTable {
public:
  SymbolTable(Ctx &ctx) : ctx(ctx) {}
  ArrayRef<Symbol *> getSymbols() const { return symVector; }

  void wrap(Symbol *sym, Symbol *real, Symbol *wrap);

  Symbol *insert(StringRef name);
  // Add a symbol returned by intern to the symbol table.
  Symbol *insert(Symbol *sym) {
    if (!sym->inserted) {
      sym->inserted = true;
      symVector.push_back(sym);
    }
    return sym;
  }
  // Return the symbol named `name`, creating one that is not yet in the symbol
  // table if needed. This is thread-safe while `concurrent` is true.
  Symbol *intern(llvm::CachedHashStringRef name);
  // Look up an already-interned symbol (including uninserted COMDAT keys)
  // without locking. Must only be called when `concurrent` is false.
  Symbol *lookupInterned(llvm::CachedHashStringRef name) const {
    assert(!concurrent);
    return shards[name.hash() >> ShardShift].lookup(name);
  }
  // True while worker threads run. The shards are locked only then.
  bool concurrent = false;

  template <typename T> Symbol *addSymbol(const T &newSym) {
    Symbol *sym = insert(newSym.getName());
    sym->resolve(ctx, newSym);
    return sym;
  }
  Symbol *addAndCheckDuplicate(const Defined &newSym);

  void scanVersionScript();

  Symbol *find(StringRef name);

  Symbol *addUnusedUndefined(StringRef name,
                             uint8_t binding = llvm::ELF::STB_GLOBAL);

  // Set of .so files to not link the same shared object file more than once.
  llvm::DenseMap<llvm::CachedHashStringRef, SharedFile *> soNames;

  // Return the prevailing file for a COMDAT group signature. Only populated
  // lazily on the error diagnostic path for discarded section references.
  const InputFile *lookupComdatGroup(StringRef sig);

  // The Map of __acle_se_<sym>, <sym> pairs found in the input objects.
  // Key is the <sym> name.
  llvm::SmallMapVector<StringRef, ArmCmseEntryFunction, 1> cmseSymMap;

  // Map of symbols defined in the Arm CMSE import library. The linker must
  // preserve the addresses in the output objects.
  llvm::StringMap<Defined *> cmseImportLib;

  // True if <sym> from the input Arm CMSE import library is written to the
  // output Arm CMSE import library.
  llvm::StringMap<bool> inCMSEOutImpLib;

private:
  SmallVector<Symbol *, 0> findByVersion(SymbolVersion ver);

  llvm::StringMap<SmallVector<Symbol *, 0>> &getDemangledSyms();
  bool assignExactVersion(SymbolVersion ver, uint16_t versionId);

  Ctx &ctx;

  // Shard by the high bits of the hash so that lookups and insertions run in
  // parallel. Lookups are lock-free: buckets are only populated (never deleted)
  // and published with a release store on `sym`; resized tables are published
  // with a release store on `table` while previous tables remain alive until
  // SymbolTable destruction.
  struct Bucket {
    const char *data;
    uint32_t size;
    uint32_t hash;
    std::atomic<Symbol *> sym{nullptr};
  };
  struct Table {
    uint32_t mask;
    uint32_t count = 0;
    std::unique_ptr<Bucket[]> buckets;
    explicit Table(uint32_t numBuckets)
        : mask(numBuckets - 1),
          buckets(std::make_unique<Bucket[]>(numBuckets)) {}
    void insertUnchecked(const char *p, uint32_t sz, uint32_t h, Symbol *sym) {
      uint32_t idx = h & mask;
      while (buckets[idx].sym.load(std::memory_order_relaxed))
        idx = (idx + 1) & mask;
      Bucket &b = buckets[idx];
      b.data = p;
      b.size = sz;
      b.hash = h;
      b.sym.store(sym, std::memory_order_relaxed);
      ++count;
    }
    void rehashFrom(const Table &src) {
      uint32_t srcSize = src.mask + 1;
      for (uint32_t i = 0; i != srcSize; ++i) {
        const Bucket &oldB = src.buckets[i];
        if (Symbol *oldSym = oldB.sym.load(std::memory_order_relaxed))
          insertUnchecked(oldB.data, oldB.size, oldB.hash, oldSym);
      }
    }
  };
  struct alignas(64) Shard {
    std::atomic<Table *> table{nullptr};
    std::mutex mu;
    SmallVector<std::unique_ptr<Table>, 0> tables;

    Symbol *lookup(llvm::CachedHashStringRef name) const {
      const Table *t = table.load(std::memory_order_acquire);
      if (!t)
        return nullptr;
      uint32_t h = name.hash();
      uint32_t mask = t->mask;
      const char *p = name.data();
      uint32_t sz = name.size();
      const Bucket *buckets = t->buckets.get();
      for (uint32_t idx = h & mask;; idx = (idx + 1) & mask) {
        const Bucket &b = buckets[idx];
        Symbol *sym = b.sym.load(std::memory_order_acquire);
        if (!sym)
          return nullptr;
        if (b.hash == h && b.size == sz &&
            (sz == 0 || b.data == p || std::memcmp(b.data, p, sz) == 0))
          return sym;
      }
    }
    Symbol *intern(llvm::CachedHashStringRef name, bool concurrent);
    void set(llvm::CachedHashStringRef name, Symbol *sym);
  };
  static constexpr unsigned ShardBits = 10;
  static constexpr unsigned ShardShift = 32 - ShardBits;
  static constexpr size_t NumShards = 1u << ShardBits;
  std::array<Shard, NumShards> shards;
  Shard &getShard(llvm::CachedHashStringRef key) {
    return shards[key.hash() >> ShardShift];
  }

  llvm::once_flag comdatGroupsOnce;
  llvm::DenseMap<llvm::CachedHashStringRef, const InputFile *> comdatGroups;

  // Global symbols in insertion order, which must be deterministic even when
  // cross linking.
  SmallVector<Symbol *, 0> symVector;

  // A map from demangled symbol names to their symbol objects.
  // This mapping is 1:N because two symbols with different versions
  // can have the same name. We use this map to handle "extern C++ {}"
  // directive in version scripts.
  std::optional<llvm::StringMap<SmallVector<Symbol *, 0>>> demangledSyms;
};

} // namespace lld::elf

#endif
