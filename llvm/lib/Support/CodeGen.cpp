//===-- CodeGen.cpp - CodeGen Concept Helpers -----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Out-of-line string parsing and formatting helpers for CodeGen enums.
//
//===----------------------------------------------------------------------===//

#include "llvm/Support/CodeGen.h"

namespace llvm {

StringRef getExceptionModelName(ExceptionHandling EH) {
  switch (EH) {
  case ExceptionHandling::None:
    return "none";
  case ExceptionHandling::DwarfCFI:
    return "dwarf";
  case ExceptionHandling::SjLj:
    return "sjlj";
  case ExceptionHandling::ARM:
    return "arm";
  case ExceptionHandling::WinEH:
    return "wineh";
  case ExceptionHandling::Wasm:
    return "wasm";
  case ExceptionHandling::Emscripten:
    return "emscripten";
  case ExceptionHandling::Default:
  case ExceptionHandling::AIX:
  case ExceptionHandling::ZOS:
    break;
  }
  return "";
}

std::optional<ExceptionHandling> parseExceptionModel(StringRef Name) {
  if (Name == "none")
    return ExceptionHandling::None;
  if (Name == "dwarf")
    return ExceptionHandling::DwarfCFI;
  if (Name == "sjlj")
    return ExceptionHandling::SjLj;
  if (Name == "arm")
    return ExceptionHandling::ARM;
  if (Name == "wineh")
    return ExceptionHandling::WinEH;
  if (Name == "wasm")
    return ExceptionHandling::Wasm;
  if (Name == "emscripten")
    return ExceptionHandling::Emscripten;
  return std::nullopt;
}

StringRef getLongDoubleFormatName(LongDoubleFormat Format) {
  switch (Format) {
  case LongDoubleFormat::IEEEsingle:
    return "float";
  case LongDoubleFormat::IEEEdouble:
    return "double";
  case LongDoubleFormat::X87DoubleExtended:
    return "x86_fp80";
  case LongDoubleFormat::IEEEquad:
    return "fp128";
  case LongDoubleFormat::PPCDoubleDouble:
    return "ppc_fp128";
  }
  return "";
}

std::optional<LongDoubleFormat> parseLongDoubleFormat(StringRef Name) {
  if (Name == "float")
    return LongDoubleFormat::IEEEsingle;
  if (Name == "double")
    return LongDoubleFormat::IEEEdouble;
  if (Name == "x86_fp80")
    return LongDoubleFormat::X87DoubleExtended;
  if (Name == "fp128")
    return LongDoubleFormat::IEEEquad;
  if (Name == "ppc_fp128")
    return LongDoubleFormat::PPCDoubleDouble;
  return std::nullopt;
}

namespace FloatABI {

std::optional<ABIType> parseABIType(StringRef S) {
  if (S == "soft")
    return Soft;
  if (S == "hard")
    return Hard;
  return std::nullopt;
}

StringRef getABITypeName(ABIType ABI) {
  switch (ABI) {
  case Soft:
    return "soft";
  case Hard:
    return "hard";
  case Default:
    break;
  }
  return "";
}

} // namespace FloatABI

std::optional<ThreadModel> parseThreadModel(StringRef S) {
  if (S == "posix")
    return ThreadModel::POSIX;
  if (S == "single")
    return ThreadModel::Single;
  return std::nullopt;
}

StringRef getThreadModelName(ThreadModel TM) {
  switch (TM) {
  case ThreadModel::POSIX:
    return "posix";
  case ThreadModel::Single:
    return "single";
  }
  return "";
}

std::optional<DebuggerKind> parseDebuggerTuning(StringRef S) {
  if (S == "gdb")
    return DebuggerKind::GDB;
  if (S == "lldb")
    return DebuggerKind::LLDB;
  if (S == "sce")
    return DebuggerKind::SCE;
  if (S == "dbx")
    return DebuggerKind::DBX;
  return std::nullopt;
}

StringRef getDebuggerTuningName(DebuggerKind Tuning) {
  switch (Tuning) {
  case DebuggerKind::GDB:
    return "gdb";
  case DebuggerKind::LLDB:
    return "lldb";
  case DebuggerKind::SCE:
    return "sce";
  case DebuggerKind::DBX:
    return "dbx";
  case DebuggerKind::Default:
    break;
  }
  return "";
}

} // namespace llvm
