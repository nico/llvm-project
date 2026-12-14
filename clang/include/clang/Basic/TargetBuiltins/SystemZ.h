//===--- SystemZ.h - SystemZ target specific builtin IDs --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_SYSTEMZ_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_SYSTEMZ_H

#include "clang/Basic/Builtins.h"

namespace clang {

/// SystemZ builtins
namespace SystemZ {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsSystemZ.inc"
#undef GET_BUILTIN_ENUMERATORS
  FirstZOSBuiltin,
  LastSystemZBuiltin = FirstZOSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsZOS.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
} // namespace SystemZ
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_SYSTEMZ_H
