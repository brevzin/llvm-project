//===--- Reflection.cpp - Classes for representing reflection ---*- C++ -*-===//
//
// Copyright 2024 Bloomberg Finance L.P.
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
//  This file implements the ReflectionValue class.
//
//===----------------------------------------------------------------------===//

#include "clang/AST/Reflection.h"
#include "clang/AST/ASTContext.h"
#include "clang/Lex/Token.h"

namespace clang {

// Both keys and values point into the owning ASTContext. In particular, a
// token address in a later compilation must never inherit spare capacity.
struct TokenSequenceStorage {
  struct GrowableBuffer {
    size_t Used;
    size_t Capacity;
  };
  llvm::DenseMap<const Token *, GrowableBuffer> Buffers;
  llvm::DenseMap<std::pair<const Token *, size_t>, UnnamedGlobalConstantDecl *>
      StorageFor;
};

TokenSequenceStorage &ASTContext::getTokenSequenceStorage() {
  if (!TokenStorage) {
    TokenStorage = new (*this) TokenSequenceStorage;
    addDestruction(TokenStorage);
  }
  return *TokenStorage;
}

TokenSequenceData TokenSequenceData::subseq(size_t Pos, uint64_t Count) const {
  assert(Pos <= size());
  size_t N = std::min<uint64_t>(Count, size() - Pos);
  return {N ? data() + Pos : nullptr, N};
}

APValue MaterializeTokens(ASTContext &C, TokenSequenceData TSD,
                          QualType PtrTy) {
  size_t N = TSD.size();
  if (N == 0)
    return APValue(static_cast<const Expr *>(nullptr),
                   CharUnits::fromQuantity(C.getTargetNullPointerValue(PtrTy)),
                   APValue::NoLValuePath(), /*IsNullPtr=*/true);
  auto &Storage = C.getTokenSequenceStorage().StorageFor[{TSD.data(), N}];
  if (!Storage) {
    // Its own storage: tokens that compare equal may still differ (e.g.
    // interpolated constants of different types), so equal arrays are not
    // shared -- but the same array (the same storage) always is.
    // Keep the array compact. findSubobject reads a single token on demand;
    // building an APValue per element here would make reading the front of
    // each successive suffix quadratic.
    QualType ArrTy = C.getConstantArrayType(
        C.MetaTokenTy.withConst(), llvm::APInt(64, N), nullptr,
        ArraySizeModifier::Normal, /*IndexTypeQuals=*/0);
    Storage = C.createUniqueUnnamedGlobalConstantDecl(ArrTy, APValue(TSD));
  }
  APValue::LValuePathEntry Path[] = {APValue::LValuePathEntry::ArrayIndex(0)};
  return APValue(APValue::LValueBase(Storage), CharUnits::Zero(), Path,
                 /*OnePastTheEnd=*/false);
}

TokenSequenceData getMaterializedTokens(const Decl *Storage) {
  if (auto *D = dyn_cast_or_null<UnnamedGlobalConstantDecl>(Storage))
    if (D->getValue().isTokenSequence())
      return D->getValue().getTokenSequence();
  return {};
}

TokenSequenceData AppendTokenSequenceData(ASTContext &Ctx,
                                          TokenSequenceData LHS,
                                          ArrayRef<Token> RHS) {
  if (RHS.empty())
    return LHS;
  auto &Buffers = Ctx.getTokenSequenceStorage().Buffers;
  size_t N = LHS.size() + RHS.size();
  if (!LHS.empty()) {
    auto It = Buffers.find(LHS.data());
    if (It != Buffers.end() && It->second.Used == LHS.size() &&
        N <= It->second.Capacity) {
      // (RHS may be a view of this same buffer, e.g. ts += ts; it lies
      // within the used prefix, so it does not overlap what is written.)
      std::copy(RHS.begin(), RHS.end(),
                const_cast<Token *>(LHS.data()) + LHS.size());
      It->second.Used = N;
      return TokenSequenceData(LHS.data(), N);
    }
  }
  size_t Capacity = std::max<size_t>(2 * N, 16);
  Token *Stored = new (Ctx) Token[Capacity];
  std::copy(RHS.begin(), RHS.end(), std::copy(LHS.begin(), LHS.end(), Stored));
  Buffers[Stored] = {N, Capacity};
  return TokenSequenceData(Stored, N);
}

TokenSequenceData CreateTokenSequenceData(ASTContext &Ctx,
                                          ArrayRef<Token> Tokens) {
  Token *StoredTokens = nullptr;
  if (!Tokens.empty()) {
    StoredTokens = new (Ctx) Token[Tokens.size()];
    std::copy(Tokens.begin(), Tokens.end(), StoredTokens);
  }

  return TokenSequenceData(StoredTokens, Tokens.size());
}

static bool sameToken(const Token &A, const Token &B) {
  if (A.getKind() != B.getKind())
    return false;
  if (A.isAnnotation()) {
    if (A.getAnnotationValue() == B.getAnnotationValue())
      return true;
    // Value interpolations compare structurally, not by AST node identity.
    llvm::FoldingSetNodeID AID, BID;
    APValue(TokenSequenceData(&A, 1)).Profile(AID);
    APValue(TokenSequenceData(&B, 1)).Profile(BID);
    return AID == BID;
  }
  if (A.isLiteral()) {
    if (!A.getLiteralData() || !B.getLiteralData())
      return A.getLiteralData() == B.getLiteralData();
    return StringRef(A.getLiteralData(), A.getLength()) ==
           StringRef(B.getLiteralData(), B.getLength());
  }
  // Identifier spellings are interned, including alternative operators:
  // 'and' carries an IdentifierInfo, '&&' does not.
  return A.getIdentifierInfo() == B.getIdentifierInfo();
}

bool equalTokenSequences(ArrayRef<Token> LHS, ArrayRef<Token> RHS) {
  return LHS.size() == RHS.size() &&
         (LHS.data() == RHS.data() ||
          std::equal(LHS.begin(), LHS.end(), RHS.begin(), sameToken));
}

bool TagDataMemberSpec::operator==(TagDataMemberSpec const &Rhs) const {
  return (Ty == Rhs.Ty &&
          Alignment == Rhs.Alignment &&
          BitWidth == Rhs.BitWidth &&
          Name == Rhs.Name);
}

bool TagDataMemberSpec::operator!=(TagDataMemberSpec const &Rhs) const {
  return !(*this == Rhs);
}

bool FunctionDeclSpec::operator==(FunctionDeclSpec const &Rhs) const {
  return (Source == Rhs.Source && Name == Rhs.Name &&
          TemplateParameterPrefix == Rhs.TemplateParameterPrefix &&
          ParameterPrefix == Rhs.ParameterPrefix &&
          NameOperator == Rhs.NameOperator &&
          MarkOverride == Rhs.MarkOverride &&
          MarkNoexcept == Rhs.MarkNoexcept && MarkConst == Rhs.MarkConst &&
          MarkMacro == Rhs.MarkMacro &&
          PreserveParamNames == Rhs.PreserveParamNames &&
          Respells == Rhs.Respells);
}

bool FunctionDeclSpec::operator!=(FunctionDeclSpec const &Rhs) const {
  return !(*this == Rhs);
}

}  // end namespace clang

namespace clang {
static constexpr OverloadedOperatorKind MetaOperatorOrder[] = {
    OO_None, OO_New, OO_Delete, OO_Array_New, OO_Array_Delete, OO_Coawait,
    OO_Call, OO_Subscript, OO_Arrow, OO_ArrowStar, OO_Tilde, OO_Exclaim,
    OO_Plus, OO_Minus, OO_Star, OO_Slash, OO_Percent, OO_Caret, OO_Amp,
    OO_Pipe, OO_Equal, OO_PlusEqual, OO_MinusEqual, OO_StarEqual,
    OO_SlashEqual, OO_PercentEqual, OO_CaretEqual, OO_AmpEqual, OO_PipeEqual,
    OO_EqualEqual, OO_ExclaimEqual, OO_Less, OO_Greater, OO_LessEqual,
    OO_GreaterEqual, OO_Spaceship, OO_AmpAmp, OO_PipePipe, OO_LessLess,
    OO_GreaterGreater, OO_LessLessEqual, OO_GreaterGreaterEqual, OO_PlusPlus,
    OO_MinusMinus, OO_Comma, OO_Template,
};

OverloadedOperatorKind getOverloadedOperatorForMetaIndex(unsigned Index) {
  return Index < std::size(MetaOperatorOrder) ? MetaOperatorOrder[Index]
                                              : OO_None;
}

QualType stripDeducedTypeSugar(const ASTContext &C, QualType T) {
  // Peel deduced placeholders -- repeatedly: a 'decltype(auto)' function
  // returning a call to an 'auto' one is deduced as the latter's placeholder.
  while (const auto *DT = dyn_cast<DeducedType>(T)) {
    if (!DT->isDeduced())
      return T;
    T = C.getQualifiedType(DT->getDeducedType(), T.getLocalQualifiers());
  }
  // A placeholder buried under a reference or pointer ('auto&&' deduced as
  // 'int&'): only the canonical type is free of it.
  if (const DeducedType *DT = T->getContainedDeducedType();
      DT && DT->isDeduced())
    return C.getCanonicalType(T);
  return T;
}

OverloadedOperatorKind getOverloadedOperatorForTokenKind(tok::TokenKind Kind) {
  switch (Kind) {
#define OVERLOADED_OPERATOR(Name, Spelling, Token, Unary, Binary, MemberOnly)  \
  case tok::Token:                                                             \
    return OO_##Name;
#define OVERLOADED_OPERATOR_MULTI(Name, Spelling, Unary, Binary, MemberOnly)
#include "clang/Basic/OperatorKinds.def"
  default:
    return OO_None;
  }
}

static constexpr tok::TokenKind MetaPunctuators[] = {
#define META_PUNCTUATOR(Name, TokenKind, Spelling) tok::TokenKind,
#include "clang/AST/MetaPunctuators.def"
};

unsigned getMetaIndexForPunctuator(tok::TokenKind Kind) {
  for (unsigned I = 0; I != std::size(MetaPunctuators); ++I)
    if (MetaPunctuators[I] == Kind)
      return I;
  return ~0u;
}

tok::TokenKind getPunctuatorForMetaIndex(unsigned Index) {
  return Index < std::size(MetaPunctuators) ? MetaPunctuators[Index]
                                            : tok::unknown;
}

unsigned getMetaIndexForOverloadedOperator(OverloadedOperatorKind OO) {
  const auto *It = llvm::find(MetaOperatorOrder, OO);
  return It == std::end(MetaOperatorOrder) ? 0 : It - MetaOperatorOrder;
}

} // namespace clang
