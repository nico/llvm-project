//===--- ARM.h - ARM target specific builtin IDs ----------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_ARM_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_ARM_H

#include "clang/Basic/Builtins.h"
#include "llvm/Support/ErrorHandling.h"
#include <cstdint>

namespace clang {

namespace NEON {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
#define GET_NEON_BUILTIN_ENUMERATORS
#include "clang/Basic/arm_neon.inc"
  FirstFp16Builtin,
  LastNeonBuiltin = FirstFp16Builtin - 1,
#include "clang/Basic/arm_fp16.inc"
#undef GET_NEON_BUILTIN_ENUMERATORS
  FirstTSBuiltin
};
}

/// ARM builtins
namespace ARM {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
  LastNEONBuiltin = NEON::FirstTSBuiltin - 1,
#define GET_MVE_BUILTIN_ENUMERATORS
#include "clang/Basic/arm_mve_builtins.inc"
#undef GET_MVE_BUILTIN_ENUMERATORS
  FirstCDEBuiltin,
  LastMVEBuiltin = FirstCDEBuiltin - 1,
#define GET_CDE_BUILTIN_ENUMERATORS
#include "clang/Basic/arm_cde_builtins.inc"
#undef GET_CDE_BUILTIN_ENUMERATORS
  FirstARMBuiltin,
  LastCDEBuiltin = FirstARMBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsARM.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
}

/// Flags to identify the types for overloaded Neon builtins.
///
/// These must be kept in sync with the flags in utils/TableGen/NeonEmitter.h.
class NeonTypeFlags {
  enum {
    EltTypeMask = 0xf,
    UnsignedFlag = 0x10,
    QuadFlag = 0x20
  };
  uint32_t Flags;

public:
  enum EltType {
    Int8,
    Int16,
    Int32,
    Int64,
    Poly8,
    Poly16,
    Poly64,
    Poly128,
    Float16,
    Float32,
    Float64,
    BFloat16,
    MFloat8
  };

  NeonTypeFlags(unsigned F) : Flags(F) {}
  NeonTypeFlags(EltType ET, bool IsUnsigned, bool IsQuad) : Flags(ET) {
    if (IsUnsigned)
      Flags |= UnsignedFlag;
    if (IsQuad)
      Flags |= QuadFlag;
  }

  EltType getEltType() const { return (EltType)(Flags & EltTypeMask); }
  bool isPoly() const {
    EltType ET = getEltType();
    return ET == Poly8 || ET == Poly16 || ET == Poly64;
  }
  bool isFloatingPoint() const {
    EltType ET = getEltType();
    return ET == Float16 || ET == Float32 || ET == Float64 || ET == BFloat16;
  }
  bool isUnsigned() const { return (Flags & UnsignedFlag) != 0; }
  bool isQuad() const { return (Flags & QuadFlag) != 0; }
  unsigned getEltSizeInBits() const {
    switch (getEltType()) {
    case Int8:
    case Poly8:
    case MFloat8:
      return 8;
    case Int16:
    case Float16:
    case Poly16:
    case BFloat16:
      return 16;
    case Int32:
    case Float32:
      return 32;
    case Int64:
    case Float64:
    case Poly64:
      return 64;
    case Poly128:
      return 128;
    }
    llvm_unreachable("Invalid NeonTypeFlag!");
  }
};

// Shared between SVE/SME and NEON
enum ImmCheckType {
#define LLVM_GET_ARM_INTRIN_IMMCHECKTYPES
#include "clang/Basic/arm_immcheck_types.inc"
#undef LLVM_GET_ARM_INTRIN_IMMCHECKTYPES
};
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_ARM_H
