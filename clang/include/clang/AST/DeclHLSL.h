//===- DeclHLSL.h - Classes for representing HLSL declarations --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
//  This file defines the HLSL-specific Decl subclasses.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_AST_DECLHLSL_H
#define LLVM_CLANG_AST_DECLHLSL_H

#include "clang/AST/Decl.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/BinaryFormat/DXContainer.h"
#include "llvm/Frontend/HLSL/HLSLRootSignature.h"
#include "llvm/Support/TrailingObjects.h"

namespace clang {

class HLSLRootSignatureDecl final
    : public NamedDecl,
      private llvm::TrailingObjects<HLSLRootSignatureDecl,
                                    llvm::hlsl::rootsig::RootElement> {
  friend TrailingObjects;

  llvm::dxbc::RootSignatureVersion Version;

  unsigned NumElems;

  llvm::hlsl::rootsig::RootElement *getElems() { return getTrailingObjects(); }

  const llvm::hlsl::rootsig::RootElement *getElems() const {
    return getTrailingObjects();
  }

  HLSLRootSignatureDecl(DeclContext *DC, SourceLocation Loc, IdentifierInfo *ID,
                        llvm::dxbc::RootSignatureVersion Version,
                        unsigned NumElems);

public:
  static HLSLRootSignatureDecl *
  Create(ASTContext &C, DeclContext *DC, SourceLocation Loc, IdentifierInfo *ID,
         llvm::dxbc::RootSignatureVersion Version,
         ArrayRef<llvm::hlsl::rootsig::RootElement> RootElements);

  static HLSLRootSignatureDecl *CreateDeserialized(ASTContext &C,
                                                   GlobalDeclID ID);

  llvm::dxbc::RootSignatureVersion getVersion() const { return Version; }

  ArrayRef<llvm::hlsl::rootsig::RootElement> getRootElements() const {
    return {getElems(), NumElems};
  }

  // Implement isa/cast/dyncast/etc.
  static bool classof(const Decl *D) { return classofKind(D->getKind()); }
  static bool classofKind(Kind K) { return K == HLSLRootSignature; }
};

} // namespace clang

#endif // LLVM_CLANG_AST_DECLHLSL_H
