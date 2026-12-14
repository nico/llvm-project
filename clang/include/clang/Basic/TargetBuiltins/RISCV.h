//===--- RISCV.h - RISCV target specific builtin IDs ------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_RISCV_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_RISCV_H

#include "clang/Basic/Builtins.h"

namespace clang {

namespace RISCVVector {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define GET_RISCVV_BUILTIN_ENUMERATORS
#include "clang/Basic/riscv_vector_builtins.inc"
  FirstSiFiveBuiltin,
  LastRVVBuiltin = FirstSiFiveBuiltin - 1,
#include "clang/Basic/riscv_sifive_vector_builtins.inc"
  FirstAndesBuiltin,
  LastSiFiveBuiltin = FirstAndesBuiltin - 1,
#include "clang/Basic/riscv_andes_vector_builtins.inc"
#undef GET_RISCVV_BUILTIN_ENUMERATORS
  FirstTSBuiltin,
};
}

/// RISCV builtins
namespace RISCV {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
  FirstRVVBuiltin = clang::Builtin::FirstTSBuiltin,
  LastRVVBuiltin = RISCVVector::FirstTSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsRISCV.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
} // namespace RISCV
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_RISCV_H
