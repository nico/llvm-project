//===--- SPIRV.h - SPIRV target specific builtin IDs ------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_SPIRV_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_SPIRV_H

#include "clang/Basic/Builtins.h"

namespace clang {

/// SPIRV builtins
namespace SPIRV {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsSPIRVCommon.inc"
#undef GET_BUILTIN_ENUMERATORS
  FirstVKBuiltin,
  LastCoreBuiltin = FirstVKBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsSPIRVVK.inc"
#undef GET_BUILTIN_ENUMERATORS
  FirstCLBuiltin,
  LastVKBuiltin = FirstCLBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsSPIRVCL.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
} // namespace SPIRV
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_SPIRV_H
