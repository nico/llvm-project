//===- Writer.h -------------------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLD_MACHO_WRITER_H
#define LLD_MACHO_WRITER_H

#include "lld/Common/LLVM.h"

#include <cstdint>

namespace lld::macho {

class OutputSection;
class InputSection;
class Symbol;

class LoadCommand {
public:
  virtual ~LoadCommand() = default;
  virtual uint32_t getSize() const = 0;
  virtual void writeTo(uint8_t *buf) const = 0;
};

template <class LP> void writeResult();
void resetWriter();

void createSyntheticSections();

// Add bindings for symbols that need weak or non-lazy bindings.
// `shard` is for the rebase entries, see numBindingShards.
// With --time-trace, adds an instant event with the process's peak memory
// use so far, to see which phases grow it.
void recordPeakMemory(StringRef phase);

void addNonLazyBindingEntries(const Symbol *, const InputSection *,
                              uint64_t offset, int64_t addend = 0,
                              bool forceOutlineAuth = false,
                              unsigned shard = 0);

extern OutputSection *firstTLVDataSection;

} // namespace lld::macho

#endif
