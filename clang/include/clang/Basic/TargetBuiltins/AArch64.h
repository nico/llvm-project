//===--- AArch64.h - AArch64 target specific builtin IDs --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_AARCH64_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_AARCH64_H

#include "clang/Basic/Builtins.h"
#include "clang/Basic/TargetBuiltins/ARM.h"
#include "llvm/Support/MathExtras.h"
#include <cstdint>

namespace clang {

namespace SVE {
enum {
  LastNEONBuiltin = NEON::FirstTSBuiltin - 1,
#define GET_SVE_BUILTIN_ENUMERATORS
#include "clang/Basic/arm_sve_builtins.inc"
#undef GET_SVE_BUILTIN_ENUMERATORS
  FirstNeonBridgeBuiltin,
  LastSveBuiltin = FirstNeonBridgeBuiltin - 1,
#define GET_SVE_BUILTINS
#define TARGET_BUILTIN(ID, TYPE, ATTRS, FEATURE) BI##ID,
#include "clang/Basic/BuiltinsAArch64NeonSVEBridge.def"
#undef TARGET_BUILTIN
#undef GET_SVE_BUILTINS
  FirstTSBuiltin,
};
}

namespace SME {
enum {
  LastSVEBuiltin = SVE::FirstTSBuiltin - 1,
#define GET_SME_BUILTIN_ENUMERATORS
#include "clang/Basic/arm_sme_builtins.inc"
#undef GET_SME_BUILTIN_ENUMERATORS
  FirstTSBuiltin,
};
}

namespace AArch64 {
enum {
  LastTIBuiltin = clang::Builtin::FirstTSBuiltin - 1,
  LastNEONBuiltin = NEON::FirstTSBuiltin - 1,
  FirstSVEBuiltin = NEON::FirstTSBuiltin,
  LastSVEBuiltin = SVE::FirstTSBuiltin - 1,
  FirstSMEBuiltin = SVE::FirstTSBuiltin,
  LastSMEBuiltin = SME::FirstTSBuiltin - 1,
#define GET_BUILTIN_ENUMERATORS
#include "clang/Basic/BuiltinsAArch64.inc"
#undef GET_BUILTIN_ENUMERATORS
  LastTSBuiltin
};
}

/// Flags to identify the types for overloaded SVE builtins.
class SVETypeFlags {
  uint64_t Flags;
  unsigned EltTypeShift;
  unsigned MemEltTypeShift;
  unsigned MergeTypeShift;
  unsigned SplatOperandMaskShift;

public:
#define LLVM_GET_SVE_TYPEFLAGS
#include "clang/Basic/arm_sve_typeflags.inc"
#undef LLVM_GET_SVE_TYPEFLAGS

  enum EltType {
#define LLVM_GET_SVE_ELTTYPES
#include "clang/Basic/arm_sve_typeflags.inc"
#undef LLVM_GET_SVE_ELTTYPES
  };

  enum MemEltType {
#define LLVM_GET_SVE_MEMELTTYPES
#include "clang/Basic/arm_sve_typeflags.inc"
#undef LLVM_GET_SVE_MEMELTTYPES
  };

  enum MergeType {
#define LLVM_GET_SVE_MERGETYPES
#include "clang/Basic/arm_sve_typeflags.inc"
#undef LLVM_GET_SVE_MERGETYPES
  };

  SVETypeFlags(uint64_t F) : Flags(F) {
    EltTypeShift = llvm::countr_zero(EltTypeMask);
    MemEltTypeShift = llvm::countr_zero(MemEltTypeMask);
    MergeTypeShift = llvm::countr_zero(MergeTypeMask);
    SplatOperandMaskShift = llvm::countr_zero(SplatOperandMask);
  }

  EltType getEltType() const {
    return (EltType)((Flags & EltTypeMask) >> EltTypeShift);
  }

  MemEltType getMemEltType() const {
    return (MemEltType)((Flags & MemEltTypeMask) >> MemEltTypeShift);
  }

  MergeType getMergeType() const {
    return (MergeType)((Flags & MergeTypeMask) >> MergeTypeShift);
  }

  unsigned getSplatOperand() const {
    return ((Flags & SplatOperandMask) >> SplatOperandMaskShift) - 1;
  }

  bool hasSplatOperand() const {
    return Flags & SplatOperandMask;
  }

  bool isLoad() const { return Flags & IsLoad; }
  bool isStore() const { return Flags & IsStore; }
  bool isGatherLoad() const { return Flags & IsGatherLoad; }
  bool isScatterStore() const { return Flags & IsScatterStore; }
  bool isStructLoad() const { return Flags & IsStructLoad; }
  bool isStructStore() const { return Flags & IsStructStore; }
  bool isZExtReturn() const { return Flags & IsZExtReturn; }
  bool isByteIndexed() const { return Flags & IsByteIndexed; }
  bool isOverloadNone() const { return Flags & IsOverloadNone; }
  bool isOverloadWhileOrMultiVecCvt() const {
    return Flags & IsOverloadWhileOrMultiVecCvt;
  }
  bool isOverloadDefault() const { return !(Flags & OverloadKindMask); }
  bool isOverloadWhileRW() const { return Flags & IsOverloadWhileRW; }
  bool isOverloadFirstandLast() const {
    return Flags & IsOverloadFirstandLast;
  }
  bool isOverloadDefaultAndOp0() const {
    return Flags & IsOverloadDefaultAndOp0;
  }
  bool isPrefetch() const { return Flags & IsPrefetch; }
  bool isReverseCompare() const { return Flags & ReverseCompare; }
  bool isAppendSVALL() const { return Flags & IsAppendSVALL; }
  bool isInsertOp1SVALL() const { return Flags & IsInsertOp1SVALL; }
  bool isGatherPrefetch() const { return Flags & IsGatherPrefetch; }
  bool isReverseUSDOT() const { return Flags & ReverseUSDOT; }
  bool isReverseMergeAnyBinOp() const { return Flags & ReverseMergeAnyBinOp; }
  bool isReverseMergeAnyAccOp() const { return Flags & ReverseMergeAnyAccOp; }
  bool isUndef() const { return Flags & IsUndef; }
  bool isTupleCreate() const { return Flags & IsTupleCreate; }
  bool isTupleGet() const { return Flags & IsTupleGet; }
  bool isTupleSet() const { return Flags & IsTupleSet; }
  bool isReadZA() const { return Flags & IsReadZA; }
  bool isWriteZA() const { return Flags & IsWriteZA; }
  bool setsFPMR() const { return Flags & SetsFPMR; }
  bool isReductionQV() const { return Flags & IsReductionQV; }
  uint64_t getBits() const { return Flags; }
  bool isFlagSet(uint64_t Flag) const { return Flags & Flag; }
};
} // end namespace clang

#endif // LLVM_CLANG_BASIC_TARGETBUILTINS_AARCH64_H
