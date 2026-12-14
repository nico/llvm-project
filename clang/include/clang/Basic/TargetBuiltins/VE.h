//===--- VE.h - VE target specific builtin IDs ------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_VE_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_VE_H

#include "clang/Basic/Builtins.h"

namespace clang {

/// VE builtins
namespace VE {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define BUILTIN(ID, TYPE, ATTRS) BI##ID,
#include "clang/Basic/BuiltinsVE.def"
  LastTSBuiltin
};
} // namespace VE
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_VE_H
