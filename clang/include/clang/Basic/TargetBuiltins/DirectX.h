//===--- DirectX.h - DirectX target specific builtin IDs --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_DIRECTX_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_DIRECTX_H

#include "clang/Basic/Builtins.h"

namespace clang {

/// DirectX builtins
namespace DirectX {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsDirectX.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
} // namespace DirectX
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_DIRECTX_H
