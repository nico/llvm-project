//===--- LoongArch.h - LoongArch target specific builtin IDs ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_LOONGARCH_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_LOONGARCH_H

#include "clang/Basic/Builtins.h"

namespace clang {

/// LoongArch builtins
namespace LoongArch {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define TARGET_BUILTIN(ID, TYPE, ATTRS, FEATURE) BI##ID,
#include "clang/Basic/BuiltinsLoongArchBase.def"
  FirstLSXBuiltin,
  LastBaseBuiltin = FirstLSXBuiltin - 1,
#include "clang/Basic/BuiltinsLoongArchLSX.def"
  FirstLASXBuiltin,
  LastLSXBuiltin = FirstLASXBuiltin - 1,
#include "clang/Basic/BuiltinsLoongArchLASX.def"
#undef TARGET_BUILTIN
  LastTSBuiltin
};
} // namespace LoongArch
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_LOONGARCH_H
