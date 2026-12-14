//===--- TargetBuiltins.h - Target specific builtin IDs ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// Enumerates target-specific builtins in their own namespaces within
/// namespace ::clang. Prefer including the per-target header under
/// clang/Basic/TargetBuiltins/ when only one target's builtins are needed.
///
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_BASIC_TARGETBUILTINS_H
#define LLVM_CLANG_BASIC_TARGETBUILTINS_H

#include "clang/Basic/Builtins.h"
#include "clang/Basic/TargetBuiltins/AArch64.h"
#include "clang/Basic/TargetBuiltins/AMDGPU.h"
#include "clang/Basic/TargetBuiltins/ARM.h"
#include "clang/Basic/TargetBuiltins/AVR.h"
#include "clang/Basic/TargetBuiltins/BPF.h"
#include "clang/Basic/TargetBuiltins/DirectX.h"
#include "clang/Basic/TargetBuiltins/Hexagon.h"
#include "clang/Basic/TargetBuiltins/LoongArch.h"
#include "clang/Basic/TargetBuiltins/Mips.h"
#include "clang/Basic/TargetBuiltins/NVPTX.h"
#include "clang/Basic/TargetBuiltins/PPC.h"
#include "clang/Basic/TargetBuiltins/RISCV.h"
#include "clang/Basic/TargetBuiltins/SPIRV.h"
#include "clang/Basic/TargetBuiltins/SystemZ.h"
#include "clang/Basic/TargetBuiltins/VE.h"
#include "clang/Basic/TargetBuiltins/WebAssembly.h"
#include "clang/Basic/TargetBuiltins/X86.h"
#include "clang/Basic/TargetBuiltins/XCore.h"
#include <algorithm>
#include <cstdint>

namespace clang {

static constexpr uint64_t LargestBuiltinID = std::max<uint64_t>(
    {ARM::LastTSBuiltin, AArch64::LastTSBuiltin, BPF::LastTSBuiltin,
     PPC::LastTSBuiltin, NVPTX::LastTSBuiltin, AMDGPU::LastTSBuiltin,
     X86::LastTSBuiltin, VE::LastTSBuiltin, RISCV::LastTSBuiltin,
     Hexagon::LastTSBuiltin, Mips::LastTSBuiltin, XCore::LastTSBuiltin,
     SystemZ::LastTSBuiltin, WebAssembly::LastTSBuiltin, AVR::LastTSBuiltin});

} // end namespace clang

#endif
