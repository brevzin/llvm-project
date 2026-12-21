//===--- SemaReflect.cpp - Semantic Analysis for Reflection ---------------===//
//
// Copyright 2024 Bloomberg Finance L.P.
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
//  This file implements semantic analysis for reflection.
//
//===----------------------------------------------------------------------===//

#include "TypeLocBuilder.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/Attr.h"
#include "clang/AST/DeclBase.h"
#include "clang/AST/MetaActions.h"
#include "clang/AST/Metafunction.h"
#include "clang/Basic/DiagnosticSema.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Lex/Token.h"
#include "clang/Sema/CXXFieldCollector.h"
#include "clang/Sema/EnterExpressionEvaluationContext.h"
#include "clang/Sema/Initialization.h"
#include "clang/Sema/Lookup.h"
#include "clang/Sema/ParsedTemplate.h"
#include "clang/Sema/Sema.h"
#include "clang/Sema/Template.h"
#include "clang/Sema/TemplateDeduction.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"
#include "llvm/Support/raw_ostream.h"

using namespace clang;
using namespace sema;

namespace {

TemplateArgumentListInfo addLocToTemplateArgs(Sema &S,
                                              ArrayRef<TemplateArgument> Args,
                                              SourceLocation ExprLoc) {
  auto convert = [&](const TemplateArgument &TA) -> TemplateArgumentLoc {
    return S.getTrivialTemplateArgumentLoc(TA,
                                           TA.getNonTypeTemplateArgumentType(),
                                           ExprLoc);
  };

  TemplateArgumentListInfo Result;
  for (const TemplateArgument &Arg : Args)
    if (Arg.getKind() == TemplateArgument::Pack)
      for (const TemplateArgument &TA : Arg.getPackAsArray())
        Result.addArgument(convert(TA));
    else
      Result.addArgument(convert(Arg));

  return Result;
}

Expr *CreateRefToDecl(Sema &S, ValueDecl *D, SourceLocation ExprLoc) {
  CXXScopeSpec SS;
  if (const auto *RDC = dyn_cast<RecordDecl>(D->getDeclContext())) {
    QualType QT = RDC->getASTContext().getCanonicalTagType(RDC);
    TypeSourceInfo *TSI = S.Context.CreateTypeSourceInfo(QT, 0);
    SS.Make(S.Context, TSI->getTypeLoc(), ExprLoc);
  }

  ExprValueKind ValueKind = VK_LValue;
  if (auto *VTSD = dyn_cast<VarTemplateSpecializationDecl>(D);
      VTSD && VTSD->getTemplateSpecializationKind() == TSK_Undeclared) {
    const TemplateArgumentList &TAList = VTSD->getTemplateArgs();
    TemplateArgumentListInfo TAListInfo(
            addLocToTemplateArgs(S, TAList.asArray(), ExprLoc));

    CXXScopeSpec SS;
    DeclarationNameInfo DNI(VTSD->getDeclName(), ExprLoc);
    ExprResult ER = S.CheckVarTemplateId(SS, DNI,
                                         VTSD->getSpecializedTemplate(),
                                         VTSD->getSpecializedTemplate(),
                                         ExprLoc, &TAListInfo);
    return ER.get();
  } else {
    QualType QT(D->getType());
    if (isa<EnumConstantDecl>(D))
      ValueKind = VK_PRValue;
    else if (auto *MD = dyn_cast<CXXMethodDecl>(D); MD && !MD->isStatic())
      ValueKind = VK_PRValue;
    else if (auto *RT = QT->getAs<ReferenceType>()) {
      QT = RT->getPointeeType();
      ValueKind = VK_LValue;
    }

    return S.BuildDeclRefExpr(D, QT, ValueKind, ExprLoc, &SS);
  }
}

Decl *findInjectionCone(Decl *ContainingDecl) {
  for (Decl *Ctx = ContainingDecl; Ctx;
       Ctx = cast<Decl>(Ctx->getDeclContext())) {
    if (isa<RecordDecl, FunctionDecl, TranslationUnitDecl>(Ctx))
      return Ctx;
  }
  llvm_unreachable("should have terminated at a TranslationUnitDecl");
}

bool CheckReflectVar(Sema &S, VarDecl *VD, SourceRange Range) {
  // Reflections of 'init-capture's are always ill-formed.
  if (VD->isInitCapture()) {
    S.Diag(Range.getBegin(), diag::err_reflect_init_capture) << Range;
    return true;
  }

  if (isa<RequiresExprBodyDecl>(VD->getDeclContext())) {
    assert(isa<ParmVarDecl>(VD));
    S.Diag(Range.getBegin(), diag::err_reflect_local_requires_param) << Range;
    return true;
  }

  // All other cases that aren't local entities are fine.
  if (!VD->isLocalVarDeclOrParm() || VD->isStaticLocal())
    return false;

  // Check for an intervening lambda scope.
  for (DeclContext *DC = S.CurContext; DC != VD->getDeclContext();
       DC = DC->getParent()) {
    assert(DC && "Var context not a parent of the current context");
    if (auto *RD = dyn_cast<CXXRecordDecl>(DC); RD && RD->isLambda()) {
      // Consteval blocks are implemented as immediately-invoked lambdas.
      // They shouldn't prevent reflecting on local entities since
      // everything is resolved at compile time.
      if (RD->isConstevalBlockLambda())
        continue;
      S.Diag(Range.getBegin(), diag::err_reflect_intervening_lambda) << Range;
      return true;
    }
  }
  return false;
}

bool CheckSpliceVar(Sema &S, VarDecl *VD, SourceRange Range) {
  // All non-local entities are fine.
  if (!VD->isLocalVarDeclOrParm() || VD->isStaticLocal())
    return false;

  // Unevaluated contexts are fine.
  //
  // We should also ignore any enclosing 'typeid' expressions, but clang (as far
  // as I can tell) doesn't implement that for lambda captures either, so we
  // likewise ignore that here.
  if (!S.currentEvaluationContext().isPotentiallyEvaluated())
    return false;

  // Check for an intervening lambda scope.
  for (DeclContext *DC = S.CurContext; DC != VD->getDeclContext();
       DC = DC->getParent()) {
    if (!DC) return false;
    if (auto *RD = dyn_cast<CXXRecordDecl>(DC); RD && RD->isLambda()) {
      S.Diag(Range.getBegin(), diag::err_splice_intervening_lambda)
          << VD << Range;
      S.Diag(VD->getLocation(), diag::note_entity_declared_at) << VD;
      return true;
    }
  }
  return false;
}

APValue MaybeUnproxy(ASTContext &C, APValue RV) {
  assert(RV.isReflection());

  if (!RV.isReflectedEntityProxy())
    return RV;

  NamedDecl *ND = RV.getReflectedEntityProxy()->getTargetDecl();
  if (auto *T = dyn_cast<TypedefNameDecl>(ND)) {
    QualType QT = T->getUnderlyingType();
    return APValue(ReflectionKind::Type, QT.getAsOpaquePtr());
  } else if (auto *T = dyn_cast<TypeDecl>(ND)) {
    QualType QT = C.getTypeDeclType(T);
    return APValue(ReflectionKind::Type, QT.getAsOpaquePtr());
  } else if (auto *T = dyn_cast<TemplateDecl>(ND)) {
    return APValue(ReflectionKind::Template, T);
  }

  return APValue(ReflectionKind::Declaration, ND);
}

class MetaActionsImpl : public MetaActions {
  Sema &S;

  void populateTemplateArgumentListInfo(TemplateArgumentListInfo &TAListInfo,
                                        ArrayRef<TemplateArgument> TArgs,
                                        SourceLocation InstantiateLoc) {
    // Non-type template arguments are constant-expressions, so make sure any
    // expressions are formed are considered in an immediate function context.
    EnterExpressionEvaluationContext Ctx(
        S, Sema::ExpressionEvaluationContext::ImmediateFunctionContext);

    for (const TemplateArgument &Arg : TArgs)
      TAListInfo.addArgument(
           S.getTrivialTemplateArgumentLoc(Arg,
                                           Arg.getNonTypeTemplateArgumentType(),
                                           InstantiateLoc));
    TAListInfo.setLAngleLoc(InstantiateLoc);
    TAListInfo.setRAngleLoc(InstantiateLoc);
  }

public:
  MetaActionsImpl(Sema &S) : MetaActions(), S(S) { }

  Decl *CurrentCtx() const override {
    return cast<Decl>(S.CurContext);
  }

  // Counted per the outermost enclosing function -- which a unique name
  // declared anywhere in it (a local, or a label, which is function-wide)
  // must be unique within -- else per the innermost enclosing class, else per
  // translation unit. A lambda, and so a consteval block, is transparent: its
  // names belong to what encloses it. Each template specialization is its own
  // definition, so the numbers don't depend on the order of instantiation.
  unsigned NextUniqueNameOrdinal() override {
    const Decl *Function = nullptr, *Class = nullptr;
    for (DeclContext *DC = S.CurContext; DC; DC = DC->getParent()) {
      if (auto *RD = dyn_cast<CXXRecordDecl>(DC)) {
        if (!RD->isLambda() && !Class)
          Class = RD;
      } else if (auto *FD = dyn_cast<FunctionDecl>(DC)) {
        if (auto *MD = dyn_cast<CXXMethodDecl>(FD);
            !MD || !MD->getParent()->isLambda())
          Function = FD;
      }
    }
    const Decl *Key = Function ? Function
                      : Class  ? Class
                               : S.Context.getTranslationUnitDecl();
    return ++S.UniqueNameOrdinals[Key];
  }

  bool IsAccessible(NamedDecl *Target, DeclContext *Ctx,
                    CXXRecordDecl *NamingCls) override {
    bool Result = false;

    // If 'Target' is a (possibly nested) anonymous struct/union or unscoped
    // enumerator, replace it with its parent recursively until it's no longer
    // such a member.
    while (Target && Target->getDeclContext() &&
           Target->getDeclContext() != NamingCls &&
           [](DeclContext *DC) {
             if (auto *RD = dyn_cast<CXXRecordDecl>(DC))
               return RD->isAnonymousStructOrUnion();
             else return DC->isTransparentContext();
           }(Target->getDeclContext()))
      if (isa<TranslationUnitDecl>(Target->getDeclContext()))
        // Can happen if Target was a member of a static anonymous union at
        // namespace scope.
        return true;
      else
        Target = cast<NamedDecl>(Target->getDeclContext());

    if (auto *Cls = dyn_cast_or_null<CXXRecordDecl>(Target->getDeclContext())) {
      if (Cls != NamingCls &&
          !S.IsDerivedFrom(SourceLocation{},
                           NamingCls->getASTContext().getCanonicalTagType(NamingCls),
                           Cls->getASTContext().getCanonicalTagType(Cls)))
        return false;
      else if (NamingCls->isAnonymousStructOrUnion())
        // Clang's access-checking machinery isn't equipped to deal with checks
        // where the "naming" class (ha!) is anonymous - can't imagine why!
        return true;

      DeclContext *PreviousDC = S.CurContext;
      {
        S.CurContext = Ctx;
        Result = S.IsSimplyAccessible(Target, NamingCls, QualType{});
        S.CurContext = PreviousDC;
      }
    }
    return Result;
  }

  bool IsAccessibleBase(QualType BaseTy, QualType DerivedTy,
                        const CXXBasePath &Path,
                        DeclContext *Ctx, SourceLocation AccessLoc) override {
    Sema::AccessResult Result;

    DeclContext *PreviousDC = S.CurContext;
    {
      S.CurContext = Ctx;
      auto Undelayed = S.DelayedDiagnostics.pushUndelayed();
      Result = S.CheckBaseClassAccess(AccessLoc, BaseTy, DerivedTy, Path, 0,
                                      /*ForceCheck=*/true,
                                      /*ForceUnprivileged=*/false);
      S.DelayedDiagnostics.popUndelayed(Undelayed);
      S.CurContext = PreviousDC;
    }
    return (Result == Sema::AR_accessible);
  }

  bool EnsureInstantiated(Decl *D, SourceRange Range) override {
    auto validateConstraints = [&](TemplateDecl *TDecl,
                                 ArrayRef<TemplateArgument> TArgs) {
      MultiLevelTemplateArgumentList MLTAL(TDecl, TArgs, false);
      if (S.EnsureTemplateArgumentListConstraints(TDecl, MLTAL, Range))
        return false;

      return true;
    };

    // Cover case of static variables in a specialization not yet referenced.
    if (auto *VD = dyn_cast<VarDecl>(D); VD && VD->hasGlobalStorage())
      S.MarkVariableReferenced(Range.getBegin(), VD);

    // (A specialization being instantiated is already on its way; e.g., the
    // query is in its definition.)
    if (auto *CTSD = dyn_cast<ClassTemplateSpecializationDecl>(D);
        CTSD && !CTSD->isCompleteDefinition() && !CTSD->isBeingDefined()) {
      if (!validateConstraints(CTSD->getSpecializedTemplate(),
                               CTSD->getTemplateArgs().asArray()))
        return true;

      if (S.InstantiateClassTemplateSpecialization(
              Range.getBegin(), CTSD, TSK_ExplicitInstantiationDefinition, false,
              false))
        return false;

      S.InstantiateClassTemplateSpecializationMembers(
              Range.getBegin(), CTSD, TSK_ExplicitInstantiationDefinition);
    } else if (auto *VTSD = dyn_cast<VarTemplateSpecializationDecl>(D);
        VTSD && !VTSD->isCompleteDefinition()) {
      if (!validateConstraints(VTSD->getSpecializedTemplate(),
                               VTSD->getTemplateArgs().asArray()))
        return true;

      S.InstantiateVariableDefinition(Range.getBegin(), VTSD, true, true);
    } else if (auto *FD = dyn_cast<FunctionDecl>(D);
               FD && FD->isTemplateInstantiation()) {
      if (FD->getTemplateSpecializationArgs())
        if (!validateConstraints(FD->getPrimaryTemplate(),
                                 FD->getTemplateSpecializationArgs()->asArray()))
        return true;

      S.InstantiateFunctionDefinition(Range.getBegin(), FD, true, true);
    } else if (auto *TD = dyn_cast<TagDecl>(D);
               TD && !TD->isCompleteDefinition()) {
      // Tag types that are not specialization decls (e.g., member classes of
      // class template instantiations) can still have an instantiable
      // definition; the completion machinery knows how to find it.
      (void)S.isCompleteType(Range.getBegin(),
                             S.Context.getCanonicalTagType(TD));
    }
    return true;
  }

  bool EnsureDeducedReturnType(FunctionDecl *FD, SourceLocation Loc) override {
    if (!FD->getReturnType()->isUndeducedType())
      return true;
    if (FD->isInvalidDecl() || !FD->getTemplateInstantiationPattern())
      return false;
    // Don't instantiate a member's definition while its class is still being
    // defined (e.g., a class template specialization being instantiated):
    // the definition may need the complete class.
    if (auto *RD = dyn_cast<CXXRecordDecl>(FD->getLexicalDeclContext());
        RD && RD->isBeingDefined())
      return false;
    return !S.DeduceReturnType(FD, Loc, /*Diagnose=*/false);
  }

  bool HasSatisfiedConstraints(FunctionDecl *FD) override {
    bool Result = true;
    if (FD->getTrailingRequiresClause()) {
      ConstraintSatisfaction Sat;
      Result = !S.CheckFunctionConstraints(FD, Sat, SourceLocation{}, false) &&
               Sat.IsSatisfied;
    }
    return Result;
  }

  bool CheckTemplateArgumentList(TemplateDecl *TD,
                                 SmallVectorImpl<TemplateArgument> &TArgs,
                                 bool SuppressDiagnostics,
                                 SourceLocation InstantiateLoc) override {
    TemplateArgumentListInfo TAListInfo;
    populateTemplateArgumentListInfo(TAListInfo, TArgs, InstantiateLoc);

    DefaultArguments DefaultArgs;
    Sema::CheckTemplateArgumentInfo CompletedTArgs;

    auto check = [&]() {
      return !S.CheckTemplateArgumentList(TD, InstantiateLoc, TAListInfo,
                                          DefaultArgs, false, CompletedTArgs,
                                          true);
    };
    bool Result;
    if (SuppressDiagnostics) {
      Sema::SuppressDiagnosticsRAII NoDiagnostics(S);
      Result = check();
    } else {
      Result = check();
    }
    TArgs = CompletedTArgs.CanonicalConverted;
    return Result;
  }

  void EnsureDeclarationOfImplicitMembers(CXXRecordDecl *RD) override {
    S.ForceDeclarationOfImplicitMembers(RD);
    // (Not in ForceDeclarationOfImplicitMembers itself: that also runs for
    // dllexport classes and when typo correction lists a class's members.)
    S.DeclareImplicitOperatorTemplate(RD);
  }

  bool NormalizeReflectConstant(QualType T, APValue &V, APValue &Result,
                                SourceLocation Loc) override {
    Result = APValue();
    CXXRecordDecl *RD = T->getAsCXXRecordDecl();
    if (!RD || !RD->hasDefinition() || !RD->hasReflectConstant() ||
        RD->hasDeletedReflectConstant()) {
      // Not customized at the top level (or deleted; the caller diagnoses the
      // structural-type violation): normalize subobjects only.
      return S.NormalizeReflectConstantValue(T, V, Loc);
    }

    CXXMethodDecl *CP = S.LookupReflectConstantCustomization(RD);
    if (!CP || CP->isDefaulted())
      return S.NormalizeReflectConstantValue(T, V, Loc);

    return S.EvaluateReflectConstantCustomization(
        S.BuildValueHolderRef(T, V, Loc), T.getUnqualifiedType(), Loc,
        Result);
  }

  bool HasUserProvidedOperatorTemplateSubobject(QualType T) override {
    return S.HasUserProvidedOperatorTemplateSubobject(T);
  }

  Expr *SynthesizeOperatorTemplateCall(QualType T, Expr *Obj,
                                       SourceLocation Loc,
                                       bool &Error) override {
    Error = false;
    CXXMethodDecl *CP =
        S.LookupUserProvidedOperatorTemplate(T->getAsCXXRecordDecl());
    if (!CP)
      return nullptr;
    ExprResult Call = S.BuildOperatorTemplateCall(Obj, CP, Loc);
    Error = Call.isInvalid();
    return Error ? nullptr : Call.get();
  }

  bool CompleteOperatorTemplateCall(QualType T, const APValue &First,
                                    bool IsSubobject, SourceLocation Loc,
                                    APValue &Obj, APValue &Value) override {
    CXXRecordDecl *RD = T->getAsCXXRecordDecl();
    if (IsSubobject && S.CheckReflectConstantSubobjectCopyable(RD, Loc))
      return true;
    return S.CompleteReflectConstantCustomization(RD, MaybeUnproxy(S.Context,
                                                                   First),
                                                  Loc, Obj) ||
           S.ReadReflectConstantObject(RD, Obj, Loc, Value);
  }

  void EnsureInstantiationOfExceptionSpec(SourceLocation Loc,
                                          FunctionDecl *FD) override {
    const FunctionProtoType *Proto = FD->getType()->castAs<FunctionProtoType>();
    if (Proto->getExceptionSpecType() == EST_Uninstantiated) {
      S.InstantiateExceptionSpec(Loc, FD);
    }
    if (Proto->getExceptionSpecType() == EST_Unevaluated) {
      S.ResolveExceptionSpec(Loc, Proto);
    }
  }

  QualType Substitute(TypeAliasTemplateDecl *TD,
                      ArrayRef<TemplateArgument> TArgs,
                      bool SuppressDiagnostics,
                      SourceLocation InstantiateLoc) override {
    TemplateArgumentListInfo TAListInfo;
    populateTemplateArgumentListInfo(TAListInfo, TArgs, InstantiateLoc);

    std::optional<Sema::SFINAETrap> Trap;
    if (SuppressDiagnostics)
      Trap.emplace(S, /*AccessCheckingSFINAE=*/true);

    // TODO(P2996): Calling 'substitute' should substitute without
    // instantiation. Should a lighter weight call be used?
    TemplateName TName(TD);
    QualType QT = S.CheckTemplateIdType(
        ElaboratedTypeKeyword::None, TName, InstantiateLoc, TAListInfo,
        /*Scope=*/nullptr, /*ForNestedNameSpecifier=*/false);
    if (Trap && Trap->hasErrorOccurred())
      return QualType();
    return QT;
  }

  FunctionDecl *Substitute(FunctionTemplateDecl *TD,
                           ArrayRef<TemplateArgument> TArgs,
                           bool SuppressDiagnostics,
                           SourceLocation InstantiateLoc) override {
    void *InsertPos;
    FunctionDecl *Spec = TD->findSpecialization(TArgs, InsertPos);
    if (!Spec) {
      auto *TArgsCopy = TemplateArgumentList::CreateCopy(S.Context, TArgs);

      std::optional<Sema::SFINAETrap> Trap;
      if (SuppressDiagnostics)
        Trap.emplace(S, /*AccessCheckingSFINAE=*/true);

      // TODO(P2996): Calling 'substitute' should substitute without
      // instantiation. Should a lighter weight call be used?
      Spec = S.InstantiateFunctionDeclaration(TD, TArgsCopy, InstantiateLoc);
      if (!Spec || (Trap && Trap->hasErrorOccurred()))
        return nullptr;

      // Only instantiate the body if the signature has an undeduced type.
      if (Spec->getType()->isUndeducedType())
        S.InstantiateFunctionDefinition(InstantiateLoc, Spec);
    }
    if (Spec && Spec->isInvalidDecl())
      return nullptr;
    return Spec;
  }

  VarDecl *Substitute(VarTemplateDecl *TD, ArrayRef<TemplateArgument> TArgs,
                      bool SuppressDiagnostics,
                      SourceLocation InstantiateLoc) override {
    void *InsertPos;
    VarDecl *Spec = TD->findSpecialization(TArgs, InsertPos);
    if (!Spec) {
      TemplateArgumentListInfo TAListInfo;
      populateTemplateArgumentListInfo(TAListInfo, TArgs, InstantiateLoc);

      std::optional<Sema::SFINAETrap> Trap;
      if (SuppressDiagnostics)
        Trap.emplace(S, /*AccessCheckingSFINAE=*/true);

      DeclResult Result = S.CheckVarTemplateId(TD, InstantiateLoc,
                                               InstantiateLoc, TAListInfo,
                                               /*SetWrittenArgs=*/false);
      if (Result.isInvalid() || (Trap && Trap->hasErrorOccurred()))
        return nullptr;
      Spec = cast<VarTemplateSpecializationDecl>(Result.get());

      if (!Spec->getTemplateSpecializationKind())
        Spec->setTemplateSpecializationKind(TSK_ImplicitInstantiation);
    }
    if (Spec && Spec->isInvalidDecl())
      return nullptr;
    return Spec;
  }

  Expr *Substitute(ConceptDecl *TD, ArrayRef<TemplateArgument> TArgs,
                   bool SuppressDiagnostics,
                   SourceLocation InstantiateLoc) override {
    TemplateArgumentListInfo TAListInfo;
    populateTemplateArgumentListInfo(TAListInfo, TArgs, InstantiateLoc);

    CXXScopeSpec SS;
    DeclarationNameInfo DNI(TD->getDeclName(), InstantiateLoc);

    std::optional<Sema::SFINAETrap> Trap;
    if (SuppressDiagnostics)
      Trap.emplace(S, /*AccessCheckingSFINAE=*/true);

    ExprResult Result = S.CheckConceptTemplateId(SS, InstantiateLoc, DNI, TD,
                                                 TD, &TAListInfo);
    if (Result.isInvalid() || (Trap && Trap->hasErrorOccurred()))
      return nullptr;
    return Result.get();
  }

  Expr *
  SynthesizeDirectMemberAccess(Expr *Obj, CXXReflectExpr *Mem,
                               SourceLocation PlaceholderLoc) override {
    SpliceResult SR = S.BuildSpliceSpecifier(PlaceholderLoc, Mem,
                                             PlaceholderLoc, nullptr);
    if (SR.isInvalid())
      return nullptr;
    SpliceSpecifier *SS = SR.get();

    ExprResult SpliceExpr = S.BuildReflectionSpliceExpr(SourceLocation(), SS,
                                                        true);
    if (SpliceExpr.isInvalid())
      return nullptr;

    tok::TokenKind TK = Obj->getType()->isPointerType() ? tok::arrow :
                                                          tok::period;
    ExprResult Result = S.ActOnMemberAccessExpr(
        S.getCurScope(), Obj, Obj->getExprLoc(), TK,
        cast<CXXSpliceExpr>(SpliceExpr.get()));
    return Result.get();
  }

  FunctionDecl *DeduceSpecialization(FunctionTemplateDecl *TD,
                                     ArrayRef<TemplateArgument> TArgs,
                                     ArrayRef<Expr *> Args,
                                     SourceLocation InstantiateLoc) override {
    TemplateArgumentListInfo TAListInfo;
    populateTemplateArgumentListInfo(TAListInfo, TArgs, InstantiateLoc);

    sema::TemplateDeductionInfo DeductionInfo(InstantiateLoc,
                                              TD->getTemplateDepth());

    FunctionDecl *Spec;
    TemplateDeductionResult Result = S.DeduceTemplateArguments(
          TD, &TAListInfo, Args, Spec, DeductionInfo, false, true, false,
          QualType{}, Expr::Classification(), false,
          [](ArrayRef<QualType>, bool) { return false; });
    if (Result != TemplateDeductionResult::Success)
      return nullptr;

    return Spec;
  }

  Expr *SynthesizeCallExpr(Expr *Fn, MutableArrayRef<Expr *> Args) override {
    EnterExpressionEvaluationContext Ctx(
        S, Sema::ExpressionEvaluationContext::ConstantEvaluated);

    SourceRange Range(Fn->getExprLoc(),
                      Args.size() > 0 ? Args.back()->getEndLoc() :
                                        Fn->getEndLoc());
    if (auto *DRE = dyn_cast<DeclRefExpr>(Fn))
      if (auto *Ctor = dyn_cast<CXXConstructorDecl>(DRE->getDecl())) {
        QualType ClsTy = Ctor->getParent()->getASTContext().getCanonicalTagType(Ctor->getParent());
        ExprResult Result = S.BuildCXXConstructExpr(
              Fn->getExprLoc(), ClsTy, Ctor, false, Args, false, false, false,
              false, CXXConstructionKind::Complete, Range);

        return Result.get();
      }

    ExprResult Result = S.ActOnCallExpr(S.getCurScope(), Fn, Fn->getExprLoc(),
                                        Args, Range.getEnd(), nullptr);
    return Result.get();
  }

  CXXMethodDecl *FunctionTypePrototype(QualType FnTy,
                                       SourceLocation Loc) override {
    CXXMethodDecl *&MD = S.FunctionTypePrototypes[FnTy.getAsOpaquePtr()];
    if (MD)
      return MD;
    ASTContext &Ctx = S.Context;
    auto *RD = CXXRecordDecl::Create(
        Ctx, TagTypeKind::Struct, Ctx.getTranslationUnitDecl(), Loc, Loc,
        &Ctx.Idents.get("__function_type_prototype"));
    RD->setImplicit();
    RD->startDefinition();
    TypeSourceInfo *TSI = Ctx.getTrivialTypeSourceInfo(FnTy, Loc);
    MD = CXXMethodDecl::Create(
        Ctx, RD, Loc, DeclarationNameInfo(&Ctx.Idents.get("__call"), Loc), FnTy,
        TSI, SC_None, /*UsesFPIntrin=*/false, /*isInline=*/true,
        ConstexprSpecKind::Constexpr, Loc);
    const auto *FPT = FnTy->castAs<FunctionProtoType>();
    SmallVector<ParmVarDecl *, 4> Params;
    for (QualType PT : FPT->getParamTypes()) {
      auto *P = ParmVarDecl::Create(Ctx, MD, Loc, Loc, nullptr, PT,
                                    Ctx.getTrivialTypeSourceInfo(PT, Loc),
                                    SC_None, nullptr);
      P->setScopeInfo(0, Params.size());
      Params.push_back(P);
    }
    MD->setParams(Params);
    MD->setAccess(AS_public);
    MD->setImplicit();
    RD->addDecl(MD);
    RD->completeDefinition();
    return MD;
  }

  bool LookupQualified(DeclContext *DC, DeclarationName Name,
                       SourceLocation Loc,
                       SmallVectorImpl<NamedDecl *> &Found) override {
    LookupResult R(S, Name, Loc, Sema::LookupOrdinaryName);
    R.suppressDiagnostics();
    if (!S.LookupQualifiedName(R, DC) || R.isAmbiguous())
      return false;
    for (NamedDecl *D : R)
      Found.push_back(D);
    return !Found.empty();
  }

  Expr *DefaultArgument(ParmVarDecl *Param, SourceLocation Loc) override {
    auto *FD = dyn_cast<FunctionDecl>(Param->getDeclContext());
    if (!FD)
      return nullptr;
    SourceLocation Use = S.CurrentMacroInvocationLoc.isValid()
                             ? S.CurrentMacroInvocationLoc
                             : Loc;
    ExprResult E = S.BuildCXXDefaultArgExpr(Use, FD, Param);
    return E.isInvalid() ? nullptr : E.get();
  }

  bool IsConvertibleType(QualType From, QualType To, bool Nothrow,
                         SourceLocation Loc) override {
    TypeSourceInfo *FromTSI = S.Context.getTrivialTypeSourceInfo(From, Loc);
    TypeSourceInfo *ToTSI = S.Context.getTrivialTypeSourceInfo(To, Loc);
    ExprResult Res = S.BuildTypeTrait(
        Nothrow ? BTT_IsNothrowConvertible : BTT_IsConvertible, Loc,
        {FromTSI, ToTSI}, Loc);
    if (Res.isInvalid())
      return false;
    return cast<TypeTraitExpr>(Res.get())->getBoolValue();
  }

  Expr *TestExpression(TokenSequenceData TSD, SourceLocation Loc) override {
    if (!S.CanParseSpeculativeExpression())
      return nullptr;
    // The speculative parse decides only whether the tokens form an
    // expression; a consteval-only value in it (a reflection, say, which the
    // macro uses only at translation time) is not one of the invocation
    // site's run-time expressions.
    unsigned Ctx = S.ExprEvalContexts.size() - 1;
    llvm::SmallPtrSet<Expr *, 4> ConstevalOnlyBefore(
        S.ExprEvalContexts[Ctx].ConstevalOnly.begin(),
        S.ExprEvalContexts[Ctx].ConstevalOnly.end());
    auto ForgetSpeculative = llvm::make_scope_exit([&] {
      if (Ctx >= S.ExprEvalContexts.size())
        return;
      auto &Now = S.ExprEvalContexts[Ctx].ConstevalOnly;
      SmallVector<Expr *, 4> Added;
      for (Expr *E : Now)
        if (!ConstevalOnlyBefore.contains(E))
          Added.push_back(E);
      for (Expr *E : Added)
        Now.erase(E);
    });
    ExprResult R =
        S.ParseSpeculativeExpressionFromParserBridge(TSD, SourceRange(Loc, Loc));
    if (R.isInvalid() || !R.get() || R.get()->containsErrors())
      return nullptr;
    return R.get();
  }

  NamedDecl *ParseMemberDeclaration(
      TokenSequenceData TSD, TokenSequenceData EnclosingTemplate,
      SourceLocation Loc, size_t &Consumed,
      TemplateParameterList *&EnclosingTPL) override {
    if (!S.CanParseMemberDecl())
      return nullptr;
    return S.ParseMemberDeclFromParserBridge(TSD, EnclosingTemplate, Loc,
                                             Consumed, EnclosingTPL);
  }

  ClassTemplateDecl *ParseTemplateHead(TokenSequenceData Head,
                                       SourceLocation Loc) override {
    if (!S.CanParseTemplateHead())
      return nullptr;
    return S.ParseTemplateHeadFromParserBridge(Head, Loc);
  }

  CXXRecordDecl *DefineAggregate(CXXRecordDecl *IncompleteDecl,
                                 ArrayRef<TagDataMemberSpec *> MemberSpecs,
                                 Decl *ContainingDecl,
                                 SourceLocation DefinitionLoc) override {
    class RestoreDeclContextTy {
      Sema &S;
      DeclContext *DC;
    public:
      RestoreDeclContextTy(Sema &S) : S(S), DC(S.CurContext) {}
      ~RestoreDeclContextTy() { S.CurContext = DC; }
    } RestoreDC(S);
    S.CurContext = IncompleteDecl->getDeclContext();

    Scope ClsScope(S.getCurScope(), Scope::ClassScope | Scope::DeclScope,
                   S.Diags);
    ClsScope.setEntity(IncompleteDecl->getDeclContext());

    DeclResult NewDeclResult;
    SmallVector<TemplateParameterList *, 1> MTP;
    {
      unsigned TypeSpec = TST_struct;
      if (IncompleteDecl->getTagKind() == TagTypeKind::Class)
        TypeSpec = TST_class;
      else if (IncompleteDecl->getTagKind() == TagTypeKind::Union)
        TypeSpec = TST_union;

      if (auto *CTSD = dyn_cast<ClassTemplateSpecializationDecl>(
                                                              IncompleteDecl)) {
        TemplateName TName(CTSD->getSpecializedTemplate());
        ParsedTemplateTy ParsedTemplate = ParsedTemplateTy::make(TName);

        SmallVector<TemplateArgument, 4> TArgs;
        {
          for (const TemplateArgument &Arg : CTSD->getTemplateArgs().asArray())
            if (Arg.getKind() == TemplateArgument::Pack)
              for (const TemplateArgument &TA : Arg.getPackAsArray())
                TArgs.push_back(TA);
            else
              TArgs.push_back(Arg);
        }

        CXXScopeSpec SS;
        SmallVector<ParsedTemplateArgument, 4> ParsedTArgs;
        for (const TemplateArgument &TArg : TArgs) {
          switch (TArg.getKind()) {
          case TemplateArgument::Type:
            ParsedTArgs.emplace_back(ParsedTemplateArgument::Type,
                                    TArg.getAsType().getAsOpaquePtr(),
                                    SourceLocation());
            break;
          case TemplateArgument::Integral: {
            IntegerLiteral *IL = IntegerLiteral::Create(S.Context,
                                                        TArg.getAsIntegral(),
                                                        TArg.getIntegralType(),
                                                        DefinitionLoc);
            ParsedTArgs.emplace_back(ParsedTemplateArgument::NonType, IL,
                                    SourceLocation());
            break;
          }
          case TemplateArgument::Template: {
            ParsedTemplateTy P = ParsedTemplateTy::make(TArg.getAsTemplate());
            ParsedTArgs.emplace_back(SourceLocation(), SS, P, SourceLocation());
            break;
          }
          case TemplateArgument::Declaration: {
            Expr *E = CreateRefToDecl(S, TArg.getAsDecl(), SourceLocation());
            ParsedTArgs.emplace_back(ParsedTemplateArgument::NonType, E,
                                     SourceLocation());
            break;
          }
          case TemplateArgument::StructuralValue: {
            Expr *E = new (S.Context) OpaqueValueExpr(
                DefinitionLoc, TArg.getStructuralValueType(), VK_PRValue);
            E = ConstantExpr::Create(S.Context, E, TArg.getAsStructuralValue());
            ParsedTArgs.emplace_back(ParsedTemplateArgument::NonType, E,
                                     SourceLocation());
            break;
          }
          // TODO(P2996): Handle other kinds of TemplateArgument.
          default:
            llvm_unreachable("unimplemented");
          }
        }

        SmallVector<TemplateIdAnnotation *, 1> CleanupList;
        TemplateIdAnnotation *TAnnot = TemplateIdAnnotation::Create(
              SourceLocation{}, SourceLocation{},
              IncompleteDecl->getIdentifier(), OO_None, ParsedTemplate,
              TNK_Type_template, SourceLocation{}, SourceLocation{},
              ParsedTArgs, false, CleanupList);

        MTP.push_back(
                S.ActOnTemplateParameterList(0, SourceLocation{},
                                             SourceLocation{}, SourceLocation{},
                                             {}, SourceLocation{},
                                             nullptr));

        NewDeclResult = S.ActOnClassTemplateSpecialization(
                &ClsScope, TypeSpec, TagUseKind::Definition, DefinitionLoc,
                SourceLocation{}, SS, *TAnnot, ParsedAttributesView::none(),
                MTP, nullptr);

        MTP.clear();
        for (auto *TAnnot : CleanupList)
          TAnnot->Destroy();
      } else {
        // Inject the tag declaration that is to be completed into
        // the current scope. This is needed to ensure that the created Decl is
        // constructed as a redeclaration of the provided incomplete Decl.
        //
        // A more robust design might allow 'ActOnTag' to take a 'PrevDecl' as
        // an input, rather than require that it be found by name lookup.
        Scope *Sc = S.getCurScope();
        for (; Sc; Sc = Sc->getParent())
          if (Sc->isDeclScope(IncompleteDecl))
            break;
        if (!Sc)
          Sc = S.getCurScope();
        S.IdResolver.AddDecl(IncompleteDecl);
        Sc->AddDecl(IncompleteDecl);

        // Create the new tag in the current scope.
        CXXScopeSpec SS;
        TypeResult TR;
        bool OwnedDecl = true, IsDependent = false;

        NewDeclResult = S.ActOnTag(
                Sc, TypeSpec, TagUseKind::Definition,
                DefinitionLoc, SS, IncompleteDecl->getIdentifier(),
                IncompleteDecl->getBeginLoc(), ParsedAttributesView::none(),
                AS_none, SourceLocation{}, MTP, OwnedDecl, IsDependent,
                SourceLocation{}, false, TR, false, false,
                OffsetOfKind::Outside, nullptr);

        // The new tag -should- declare the same entity as the original tag.
        assert((NewDeclResult.isInvalid() ||
                declaresSameEntity(IncompleteDecl, NewDeclResult.get())) &&
               "New tag should declare same entity as original tag "
               "(scope problem?)");
      }
    }
    if (NewDeclResult.isInvalid())
      return nullptr;
    CXXRecordDecl *NewDecl = cast<CXXRecordDecl>(NewDeclResult.get());

    // Start the new definition.
    S.ActOnTagStartDefinition(&ClsScope, NewDecl);
    S.ActOnStartCXXMemberDeclarations(&ClsScope, NewDecl, SourceLocation{},
                                      false, false, SourceLocation{});

    // Derive member visibility.
    AccessSpecifier MemberAS = AS_public;

    AttributeFactory AttrFactory;
    AttributePool AttrPool(AttrFactory);

    // Iterate over member specs.
    unsigned AnonMemCtr = 0;
    for (TagDataMemberSpec *MemberSpec : MemberSpecs) {
      // Build the member declaration.
      unsigned DiagID;
      const char *PrevSpec;

      DeclSpec DS(AttrFactory);
      DS.SetStorageClassSpec(S, DeclSpec::SCS_unspecified, DefinitionLoc,
                             PrevSpec, DiagID, S.Context.getPrintingPolicy());

      ParsedType MemberTy = ParsedType::make(MemberSpec->Ty);
      DS.SetTypeSpecType(TST_typename, DefinitionLoc, PrevSpec, DiagID,
                         MemberTy, S.Context.getPrintingPolicy());

      // Create any attributes specified (i.e., alignas, no_unique_address).
      ParsedAttributesView MemberAttrs;
      if (MemberSpec->Alignment) {
        IdentifierInfo &II = S.Context.Idents.get("alignas");
        IntegerLiteral *IL = IntegerLiteral::Create(
                S.Context,
                llvm::APSInt::getUnsigned(MemberSpec->Alignment.value()),
                S.Context.getSizeType(), DefinitionLoc);

        ArgsUnion Args(IL);
        ParsedAttr::Form Form(tok::kw_alignas);

        SourceRange Range(DefinitionLoc, DefinitionLoc);
        MemberAttrs.addAtEnd(AttrPool.create(&II, Range, {}, nullptr, 0, Form));
      }
      if (MemberSpec->NoUniqueAddress) {
        IdentifierInfo &II = S.Context.Idents.get("no_unique_address");

        SourceRange Range(DefinitionLoc, DefinitionLoc);
        MemberAttrs.addAtEnd(AttrPool.create(&II, Range, {}, nullptr, 0,
                                             ParsedAttr::Form::CXX11()));
      }

      // Create declarator for the member.
      Declarator MemberDeclarator(DS, MemberAttrs, DeclaratorContext::Member);

      // Set the identifier, unless this is a zero-width bit-field.
      if (!MemberSpec->BitWidth || *MemberSpec->BitWidth > 0) {
        std::string MemberName = MemberSpec->Name.value_or(
              "__" + llvm::toString(llvm::APSInt::get(AnonMemCtr++), 10));
        IdentifierInfo &II = S.Context.Idents.get(MemberName);

        MemberDeclarator.SetIdentifier(&II, DefinitionLoc);
      }

      // Create an expression for bit-field width, if any.
      Expr *BitWidthCE = nullptr;
      if (MemberSpec->BitWidth) {
        BitWidthCE = IntegerLiteral::Create(
              S.Context, llvm::APSInt::getUnsigned(*MemberSpec->BitWidth),
              S.Context.getSizeType(), DefinitionLoc);
      }

      VirtSpecifiers VS;
      S.ActOnCXXMemberDeclarator(&ClsScope, MemberAS, MemberDeclarator, MTP,
                                 BitWidthCE, VS, ICIS_NoInit);
    }

    // Finish the member-specification and the class definition.
    S.ActOnFinishCXXMemberSpecification(&ClsScope, NewDecl->getBeginLoc(),
                                        NewDecl, SourceLocation{},
                                        SourceLocation{},
                                        ParsedAttributesView::none());
    S.ActOnTagFinishDefinition(&ClsScope, NewDecl, DefinitionLoc);
    S.ActOnPopScope(DefinitionLoc, &ClsScope);

    Decl *ExprCone = findInjectionCone(ContainingDecl);
    Decl *NewDeclCone = findInjectionCone(
            cast<Decl>(NewDecl->getDeclContext()));

    if (ExprCone != NewDeclCone && !declaresSameEntity(NewDecl, ExprCone)) {
      Decl *ProblemScope = isa<TranslationUnitDecl>(ExprCone) ? NewDeclCone
                                                              : ExprCone;

      // TODO(P2996): Implement diagnostic printing of 'ConstevalBlockDecl's.
      if (isa<ConstevalBlockDecl>(ContainingDecl)) {
        std::string Repr;
        llvm::raw_string_ostream ReprOut(Repr);

        SourceLocation Loc = ContainingDecl->getLocation();
        ReprOut << "'(consteval-block at "
                << Loc.printToString(S.Context.getSourceManager()) << ")'";

        S.Diag(DefinitionLoc, diag::err_injected_decl_outside_cone)
            << cast<NamedDecl>(NewDecl) << Repr
            << (isa<FunctionDecl>(ProblemScope) ? 1 : 0)
            << cast<NamedDecl>(ProblemScope);
      } else {
        S.Diag(DefinitionLoc, diag::err_injected_decl_outside_cone)
            << cast<NamedDecl>(NewDecl) << cast<NamedDecl>(ContainingDecl)
            << (isa<FunctionDecl>(ProblemScope) ? 1 : 0)
            << cast<NamedDecl>(ProblemScope);
      }
    }

    return NewDecl;
  }

  CXX26AnnotationAttr *Annotate(Decl *TargetDecl, const APValue &Value,
                                Decl *ContainingDecl,
                                SourceLocation DefinitionLoc) override {
    Decl *ExprCone = findInjectionCone(ContainingDecl);
    Decl *TargetDeclCone = findInjectionCone(
            cast<Decl>(TargetDecl->getDeclContext()));

    if (ExprCone != TargetDeclCone &&
        !declaresSameEntity(TargetDecl, ExprCone)) {
      Decl *ProblemScope = isa<TranslationUnitDecl>(ExprCone) ? TargetDeclCone
                                                              : ExprCone;

      // TODO(P2996): Implement diagnostic printing of 'ConstevalBlockDecl's.
      if (isa<ConstevalBlockDecl>(ContainingDecl)) {
        std::string Repr;
        llvm::raw_string_ostream ReprOut(Repr);

        SourceLocation Loc = ContainingDecl->getLocation();
        ReprOut << "'(consteval-block at "
                << Loc.printToString(S.Context.getSourceManager()) << ")'";

        S.Diag(DefinitionLoc, diag::err_injected_decl_outside_cone)
            << cast<NamedDecl>(TargetDecl) << Repr
            << (isa<FunctionDecl>(ProblemScope) ? 1 : 0)
            << cast<NamedDecl>(ProblemScope);
      } else {
        S.Diag(DefinitionLoc, diag::err_injected_decl_outside_cone)
            << cast<NamedDecl>(TargetDecl) << cast<NamedDecl>(ContainingDecl)
            << (isa<FunctionDecl>(ProblemScope) ? 1 : 0)
            << cast<NamedDecl>(ProblemScope);
      }
    }

    CXX26AnnotationAttr *Annot;
    {
      Expr *OVE = new (S.Context) OpaqueValueExpr(
            DefinitionLoc,
            Value.getTypeOfReflectedResult(S.Context),
            VK_PRValue);
      Expr *CE = ConstantExpr::Create(S.Context, OVE,
                                      Value.getReflectedValue());

      AttributeFactory AttrFactory;
      ParsedAttributes ParsedAttrs(AttrFactory);

      SourceRange Range(DefinitionLoc, DefinitionLoc);
      IdentifierInfo &II = S.Context.Idents.get("__annotation_placeholder");
      AttributeCommonInfo *ACI = ParsedAttrs.addNew(
            &II, Range, {}, nullptr, 0,
            ParsedAttr::Form::Annotation(), DefinitionLoc);

      Annot = CXX26AnnotationAttr::Create(S.Context, CE, *ACI);
      Annot->setValue(Value.getReflectedValue());
      Annot->setEqLoc(DefinitionLoc);
    }

    TargetDecl->addAttr(Annot);
    return Annot;
  }

  AttributeCommonInfo *SynthesizeAnnotation(Expr *CE,
                                            SourceLocation Loc) override {
    AttributeFactory AttrFactory;
    ParsedAttributes ParsedAttrs(AttrFactory);

    SourceRange Range(Loc, Loc);
    IdentifierInfo &II = S.Context.Idents.get("__annotation_placeholder");
    return ParsedAttrs.addNew(&II, Range, {}, nullptr, 0,
                              ParsedAttr::Form::Annotation(), Loc);
  }
};
}  // anonymous namespace

Sema::ConstevalOnlyRecorder::ConstevalOnlyRecorder(Sema &S)
    : S(S), TheExpr(nullptr) { }

Sema::ConstevalOnlyRecorder::~ConstevalOnlyRecorder() {
  assert(S.ExprEvalContexts.size() > 0 && "no evaluation context?");

  if (!TheExpr)
    return;

  // In the consteval-only operations model reflections are not consteval-only
  // values, so nothing is recorded.
  if (S.getLangOpts().ConstevalOperations)
    return;

  if (!S.isUnevaluatedContext() && !S.isImmediateFunctionContext() &&
      !S.isConstantEvaluatedContext() &&
      !S.isCheckingDefaultArgumentOrInitializer() &&
      !S.RebuildingImmediateInvocation && !TheExpr->isValueDependent())
    S.ExprEvalContexts.back().ConstevalOnly.insert(TheExpr);
}

ExprResult Sema::ConstevalOnlyRecorder::RecordAndReturn(ExprResult Res) {
  assert(!TheExpr && "TheExpr was already set");
  if (Res.isInvalid())
    return Res;

  TheExpr = Res.get();
  return Res;
}

// A using-declarator whose target scope is a namespace scope is transparent to
// the reflection operator (P4466, generalized): naming it reflects the
// declaration it names, so '^^std::int8_t' works even if '<cstdint>' declares
// it as 'namespace std { using ::int8_t; }'. Class-scope and block-scope
// using-declarators stay opaque, and reflecting them is ill-formed. Under
// entity proxy reflection, every using-declarator reflects as an entity proxy.
static bool isTransparentUsingShadow(const Sema &S,
                                     const UsingShadowDecl *USD) {
  return !S.getLangOpts().EntityProxyReflection &&
         USD->getDeclContext()->getRedeclContext()->isFileContext();
}

ExprResult Sema::ActOnCXXReflectExpr(SourceLocation OpLoc,
                                     SourceLocation TemplateKWLoc,
                                     CXXScopeSpec &SS, UnqualifiedId &Id) {
  // P4340 ext: 'operator template' can be named only in its own declaration
  // (members_of still finds it).
  if (Id.getKind() == UnqualifiedIdKind::IK_OperatorFunctionId &&
      Id.OperatorFunctionId.Operator == OO_Template) {
    Diag(Id.getBeginLoc(), diag::err_operator_template_use);
    return ExprError();
  }

  TemplateArgumentListInfo TArgBuffer;

  DeclarationNameInfo NameInfo;
  const TemplateArgumentListInfo *TArgs;
  DecomposeUnqualifiedId(Id, TArgBuffer, NameInfo, TArgs);

  LookupResult Found(*this, NameInfo, LookupReflectOperandName);

  if (Id.getKind() == UnqualifiedIdKind::IK_TemplateId &&
      Id.TemplateId->Template.get().getKind() == TemplateName::Template) {
    Found.addDecl(Id.TemplateId->Template.get().getAsTemplateDecl());
  } else if (TemplateKWLoc.isValid() && !TArgs) {
    TemplateTy Template;
    TemplateNameKind TNK = ActOnTemplateName(getCurScope(), SS, TemplateKWLoc,
                                             Id, ParsedType(), false, Template);
    // The other kinds are "undeclared templates" and "non-templates".
    // As far as I can tell, neither can reach this point.
    assert(TNK == TNK_Dependent_template_name || TNK == TNK_Function_template ||
           TNK == TNK_Type_template || TNK == TNK_Var_template ||
           TNK == TNK_Concept_template);

    return BuildCXXReflectExpr(OpLoc, TemplateKWLoc, Template.get());
  } else if (SS.isSet() && SS.getScopeRep().isDependent()) {
    ExprResult Result = BuildDependentDeclRefExpr(SS, TemplateKWLoc, NameInfo,
                                                  TArgs);
    // This should only fail if 'SS' is invalid, but that should already have
    // been diagnosed.
    assert(!Result.isInvalid());

    return BuildCXXReflectExpr(OpLoc, Result.get());
  } else if (!LookupParsedName(Found, getCurScope(), &SS, QualType()) ||
             Found.empty()) {
    CXXScopeSpec SS;
    DeclFilterCCC<VarDecl> CCC{};
    DiagnoseEmptyLookup(CurScope, SS, Found, CCC);
    return ExprError();
  }

  // Make sure the lookup was neither ambiguous nor resulting in an overload set
  // having more than one candidate.
  if (Found.isAmbiguous()) {
    return ExprError();
  } else if (Found.isOverloadedResult() && Found.end() - Found.begin() > 1) {
    Expr *Result = UnresolvedLookupExpr::Create(
          Context, nullptr, SS.getWithLocInContext(Context),
          SourceLocation(), NameInfo, false, TArgs, Found.begin(),
          Found.end(), false, false);

    return BuildCXXReflectExpr(OpLoc, Result);
  }

  NamedDecl *ND = Found.getRepresentativeDecl();

  if (auto *USD = dyn_cast<UsingShadowDecl>(ND)) {
    if (isTransparentUsingShadow(*this, USD))
      ND = USD->getUnderlyingDecl();
    else if (getLangOpts().EntityProxyReflection)
      return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(), USD);
    else {
      // (At the name: an unqualified name has no qualifier to point at.)
      Diag(NameInfo.getBeginLoc(), diag::err_reflect_using_declarator)
          << SourceRange(SS.isEmpty() ? NameInfo.getBeginLoc()
                                      : SS.getBeginLoc(),
                         NameInfo.getEndLoc());
      return ExprError();
    }
  }

  if (auto *TD = dyn_cast<TypeDecl>(ND)) {
    // A reflect-expression is a use of its operand (e.g., for the purposes of
    // -Wunused-local-typedef).
    MarkAnyDeclReferenced(NameInfo.getBeginLoc(), TD, /*MightBeOdrUse=*/false);

    QualType QT = Context.getTypeDeclType(TD);
    return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(), QT);
  }

  if (TArgs) {
    assert(isa<TemplateDecl>(ND) && !isa<ClassTemplateDecl>(ND) &&
           !isa<TypeAliasTemplateDecl>(ND));

    ExprResult Result = BuildTemplateIdExpr(SS, TemplateKWLoc, Found,
                                            /*RequiresADL=*/false, TArgs);
    if (Result.isInvalid())
      return ExprError();

    return BuildCXXReflectExpr(OpLoc, Result.get());
  }

  if (isa<NamespaceDecl, NamespaceAliasDecl, TranslationUnitDecl>(ND))
    return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(), ND);

  if (auto *VD = dyn_cast<VarDecl>(ND);
      VD && CheckReflectVar(*this, VD, Id.getSourceRange()))
    return ExprError();

  if (isa<VarDecl, BindingDecl, FunctionDecl, FieldDecl, EnumConstantDecl,
          NonTypeTemplateParmDecl, UnresolvedUsingValueDecl>(ND))
    return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(), ND);

  if (auto *TD = dyn_cast<TemplateDecl>(ND))
    return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(),
                               TemplateName(TD));

  if (auto *IFD = dyn_cast<IndirectFieldDecl>(ND))
    return BuildCXXReflectExpr(OpLoc, NameInfo.getBeginLoc(),
                               IFD->getAnonField());

  llvm_unreachable("unknown reflection operand!");
}

ExprResult Sema::ActOnCXXReflectExpr(SourceLocation OpLoc, TypeResult T) {
  ParsedTemplateArgument Arg = ActOnTemplateTypeArgument(T);
  assert(Arg.getKind() == ParsedTemplateArgument::Type);

  return BuildCXXReflectExpr(OpLoc, Arg.getNameLoc(), T.get().get());
}

ExprResult Sema::ActOnCXXReflectExpr(SourceLocation OpLoc,
                                     SourceLocation ArgLoc, Decl *D) {
  return BuildCXXReflectExpr(OpLoc, ArgLoc, D);
}

ExprResult Sema::ActOnCXXReflectExpr(SourceLocation OpLoc,
                                     ParsedTemplateArgument Template) {
  assert(Template.getKind() == ParsedTemplateArgument::Template);

  ExprResult Result = BuildCXXReflectExpr(OpLoc, Template.getNameLoc(),
                                          Template.getAsTemplate().get());
  if (!Result.isInvalid() && Template.getEllipsisLoc().isValid())
    Result = ActOnPackExpansion(Result.get(), Template.getEllipsisLoc());

  return Result;
}

ExprResult Sema::ActOnCXXReflectExpr(SourceLocation OperatorLoc,
                                     CXXSpliceExpr *E) {
  return BuildCXXReflectExpr(OperatorLoc, E);
}

/// True if the identifier at \p Tokens[I] follows a member access or a
/// nested-name-specifier ('x.N', 'p->N', 'T::N', 'x.template N', 'x.~N'),
/// where it names a member rather than whatever unqualified lookup finds.
static bool isMemberNameToken(ArrayRef<Token> Tokens, unsigned I) {
  auto IsAccess = [&](unsigned J) {
    return Tokens[J].isOneOf(tok::period, tok::arrow, tok::coloncolon);
  };
  if (I == 0)
    return false;
  if (IsAccess(I - 1))
    return true;
  return I >= 2 && Tokens[I - 1].isOneOf(tok::kw_template, tok::tilde) &&
         IsAccess(I - 2);
}

/// Record the identifier tokens of \p Tokens that name template parameters
/// in scope \p S. Binding them here, where the sequence is written, keeps
/// their meaning when the sequence is instantiated: a parameter is found
/// under the name it has at this point (an out-of-line member may rename its
/// class's parameters), and a member name that merely shares a parameter's
/// spelling is left alone.
static void bindTokenSequenceIdentifiers(
    Sema &SemaRef, Scope *S, ArrayRef<Token> Tokens, bool AsValue,
    SmallVectorImpl<TokenSequenceParamBinding> &Bindings) {
  if (!S || (!AsValue && !S->getTemplateParamParent()))
    return;

  // All tokens see the same scope. A literal may just be data, so neither
  // ambiguous lookup nor a missing declaration here is an error.
  llvm::SmallDenseMap<IdentifierInfo *, NamedDecl *, 8> Names;
  for (unsigned I = 0, N = Tokens.size(); I != N; ++I) {
    const Token &T = Tokens[I];
    if (!T.is(tok::identifier) || isMemberNameToken(Tokens, I))
      continue;
    IdentifierInfo *II = T.getIdentifierInfo();
    auto [It, Inserted] = Names.try_emplace(II, nullptr);
    if (Inserted) {
      LookupResult R(SemaRef, II, T.getLocation(), Sema::LookupOrdinaryName);
      R.suppressDiagnostics();
      if (SemaRef.LookupName(R, S, /*AllowBuiltinCreation=*/false) &&
          R.isSingleResult()) {
        It->second = R.getFoundDecl();
        // Suppress unused-variable warnings for locals that the literal
        // may reference when injected back into this scope.
        if (AsValue)
          if (auto *VD = dyn_cast<VarDecl>(It->second))
            VD->setReferenced();
      }
    }
    if (It->second && It->second->isTemplateParameter())
      Bindings.push_back({I, It->second});
  }
}

ExprResult Sema::ActOnCXXTokenSequenceReflection(Scope *S, SourceLocation OpLoc,
                                                 SourceRange OperandRange,
                                                 ArrayRef<Token> Tokens,
                                                 bool AsValue) {
  // A token literal is a std::meta::token_sequence, which the program must
  // have defined (by including <meta>); the tokens of a raw macro argument
  // stay the compiler's array until bound.
  QualType T;
  if (AsValue) {
    T = getStdMetaTokenSequenceType();
    if (T.isNull()) {
      Diag(OpLoc, diag::err_token_sequence_requires_meta);
      return ExprError();
    }
  }
  TokenSequenceData TSD = CreateTokenSequenceData(Context, Tokens);
  SmallVector<TokenSequenceParamBinding, 4> Bindings;
  bindTokenSequenceIdentifiers(*this, S, Tokens, AsValue, Bindings);
  return CXXTokenSequenceExpr::Create(Context, OpLoc, OperandRange, TSD,
                                      Bindings, T);
}

QualType Sema::getStdMetaTokenSequenceType() {
  if (!StdMetaTokenSequenceTy.isNull())
    return StdMetaTokenSequenceTy;
  NamespaceDecl *Meta = lookupStdMetaNamespace();
  if (!Meta)
    return QualType();
  LookupResult R(*this, &PP.getIdentifierTable().get("token_sequence"),
                 SourceLocation(), LookupOrdinaryName);
  R.suppressDiagnostics();
  if (!LookupQualifiedName(R, Meta) || !R.isSingleResult())
    return QualType();
  auto *RD = dyn_cast<CXXRecordDecl>(R.getFoundDecl());
  if (!RD || !RD->isCompleteDefinition())
    return QualType();
  StdMetaTokenSequenceTy = Context.getCanonicalTagType(RD);
  return StdMetaTokenSequenceTy;
}

QualType Sema::getMacroReturnType() {
  QualType T = getStdMetaTokenSequenceType();
  return T.isNull() ? Context.TokenSequenceTy : T;
}

void Sema::AddTokenSequenceStorage(CXXRecordDecl *Record) {
  // A token_sequence is the compiler's token array, held in a member no one
  // else can name: the identifier is not one a program can spell. Its default
  // initializer is the empty array, so a default-constructed sequence is
  // empty.
  SourceLocation Loc = Record->getLocation();
  QualType T = Context.TokenSequenceTy;
  auto *FD = FieldDecl::Create(
      Context, Record, Loc, Loc, &PP.getIdentifierTable().get("<tokens>"), T,
      Context.getTrivialTypeSourceInfo(T, Loc), /*BW=*/nullptr,
      /*Mutable=*/false, ICIS_CopyInit);
  FD->setAccess(AS_private);
  FD->setImplicit();
  FD->setInClassInitializer(
      CXXTokenSequenceExpr::Create(Context, Loc, SourceRange(Loc, Loc),
                                   CreateEmptyTokenSequenceData(Context), {}));
  Record->addDecl(FD);
  FieldCollector->Add(FD);
}

ExprResult Sema::BuildTokenSequenceValue(Expr *E) {
  // The compiler's token array as a std::meta::token_sequence, which the
  // program must have defined (by including <meta>).
  QualType T = getStdMetaTokenSequenceType();
  if (T.isNull()) {
    Diag(E->getBeginLoc(), diag::err_token_sequence_requires_meta);
    return ExprError();
  }
  if (E->getType()->isDependentType() || !E->getType()->isTokenSequenceType())
    return E;
  return ImplicitCastExpr::Create(Context, T, CK_TokenArrayToSequence, E,
                                  nullptr, VK_PRValue, FPOptionsOverride());
}

Expr *Sema::BuildTokenArrayFromSequence(Expr *E) {
  // Reading a token_sequence's tokens is reading its value: it does not
  // odr-use a constexpr variable it names (so a lambda or consteval block
  // need not capture one).
  if (E->isGLValue())
    if (ExprResult R = CheckTokenSequenceReadOperand(E); R.isUsable())
      E = R.get();
  return ImplicitCastExpr::Create(Context, Context.TokenSequenceTy,
                                  CK_SequenceToTokenArray, E, nullptr,
                                  VK_PRValue, FPOptionsOverride());
}

static Expr *UnwrapTokenSequence(Sema &S, Expr *E) {
  return S.BuildTokenArrayFromSequence(E);
}

enum class TokenOpTarget { MetaInfo, TokenSequence };

static Expr *TryConvertTo(Sema &S, Expr *E, TokenOpTarget Target) {
  QualType ExprTy = E->getType();
  if (ExprTy->isDependentType())
    return E;

  // If the expression is already of the desired type, no conversion needed.
  if (Target == TokenOpTarget::MetaInfo && ExprTy->isReflectionType())
    return E;
  if (Target == TokenOpTarget::TokenSequence) {
    if (ExprTy->isTokenSequenceType())
      return E;
    // A std::meta::token_sequence: the array it holds. Anything else that
    // converts to one (a list_builder, say): that conversion, then the array.
    if (ExprTy->isStdMetaTokenSequenceType())
      return UnwrapTokenSequence(S, E);
    QualType SeqTy = S.getStdMetaTokenSequenceType();
    if (SeqTy.isNull() || !ExprTy->isRecordType())
      return E;
    InitializedEntity Entity = InitializedEntity::InitializeTemporary(SeqTy);
    InitializationKind Kind =
        InitializationKind::CreateCopy(E->getBeginLoc(), E->getBeginLoc());
    InitializationSequence Seq(S, Entity, Kind, E);
    if (!Seq)
      return E;
    ExprResult Conv = Seq.Perform(S, Entity, Kind, E);
    if (Conv.isInvalid())
      return E;
    return UnwrapTokenSequence(S, Conv.get());
  }

  QualType TargetTy = S.Context.MetaInfoTy;
  InitializedEntity Entity =
      InitializedEntity::InitializeTemporary(TargetTy);
  InitializationKind Kind =
      InitializationKind::CreateCopy(E->getBeginLoc(), E->getBeginLoc());
  InitializationSequence Seq(S, Entity, Kind, E);
  if (Seq) {
    ExprResult Conv = Seq.Perform(S, Entity, Kind, E);
    if (!Conv.isInvalid())
      return Conv.get();
  }

  return E;
}

Expr *Sema::ConvertToTokenArray(Expr *E) {
  return TryConvertTo(*this, E, TokenOpTarget::TokenSequence);
}

// Try to convert to token_sequence first; if that fails, try meta::info.
// Used for interpolation contexts where either is acceptable but a
// token_sequence conversion is preferred (so it can be expanded inline
// rather than splice-evaluated).
static Expr *TryConvertToTokenSequenceOrMetaInfo(Sema &S, Expr *E) {
  Expr *Converted = TryConvertTo(S, E, TokenOpTarget::TokenSequence);
  if (Converted != E)
    return Converted;
  return TryConvertTo(S, E, TokenOpTarget::MetaInfo);
}

ExprResult Sema::ActOnTokenSequenceInterpolation(Expr *E) {
  if (isa<CXXTokenInterpolationListExpr>(E))
    return E;
  // Don't evaluate here — the expression may reference consteval function
  // parameters that aren't constant expressions at parse time but will have
  // concrete values when the token sequence is evaluated during consteval
  // evaluation. Evaluation happens in the ReflectionEvaluator when the
  // ^^{ ... } expression is evaluated.

  // If the expression is convertible to std::meta::token_sequence or
  // std::meta::info, insert that conversion. token_sequence is preferred so
  // a list_builder or similar wrapper can be expanded as raw tokens.
  Expr *Converted = TryConvertToTokenSequenceOrMetaInfo(*this, E);
  if (Converted != E || !E->getType()->isRecordType() ||
      E->getType()->isDependentType())
    return Converted;

  // Any other contiguous range of tokens (a std::span<const token>, say):
  // std::meta::detail::__tokens_of_range(E), a token_sequence of its data()
  // and size().
  if (NamespaceDecl *Meta = lookupStdMetaNamespace()) {
    LookupResult DR(*this, &PP.getIdentifierTable().get("detail"),
                    E->getBeginLoc(), LookupNamespaceName);
    DR.suppressDiagnostics();
    if (LookupQualifiedName(DR, Meta) && !DR.empty())
      if (auto *Detail = dyn_cast<NamespaceDecl>(DR.getRepresentativeDecl())) {
        LookupResult R(*this, &PP.getIdentifierTable().get("__tokens_of_range"),
                       E->getBeginLoc(), LookupOrdinaryName);
        R.suppressDiagnostics();
        if (LookupQualifiedName(R, Detail) && !R.empty()) {
          UnresolvedSet<4> Fns;
          for (NamedDecl *D : R)
            Fns.addDecl(D);
          ExprResult Callee = CreateUnresolvedLookupExpr(
              /*NamingClass=*/nullptr, NestedNameSpecifierLoc(),
              R.getLookupNameInfo(), Fns, /*PerformADL=*/false);
          if (!Callee.isInvalid()) {
            SFINAETrap Trap(*this);
            ExprResult Call = BuildCallExpr(nullptr, Callee.get(),
                                            E->getBeginLoc(), {E},
                                            E->getEndLoc());
            if (!Call.isInvalid() && !Trap.hasErrorOccurred() &&
                Call.get()->getType()->isStdMetaTokenSequenceType())
              return UnwrapTokenSequence(*this, Call.get());
          }
        }
      }
  }
  return E;
}

ExprResult Sema::BuildTokenInterpolationList(SourceLocation BeginLoc,
                                             ArrayRef<Expr *> Elements,
                                             Expr *Separator,
                                             SourceLocation EndLoc) {
  // A pack expansion is kept as written; each element it expands to is
  // converted when the list is rebuilt at instantiation.
  SmallVector<Expr *, 4> Converted;
  for (Expr *E : Elements) {
    if (isa<PackExpansionExpr>(E)) {
      Converted.push_back(E);
      continue;
    }
    if (DiagnoseUnexpandedParameterPack(E))
      return ExprError();
    ExprResult C = ActOnTokenSequenceInterpolation(E);
    if (C.isInvalid())
      return ExprError();
    Converted.push_back(C.get());
  }
  if (Separator) {
    if (DiagnoseUnexpandedParameterPack(Separator))
      return ExprError();
    ExprResult C = ActOnTokenSequenceInterpolation(Separator);
    if (C.isInvalid())
      return ExprError();
    Separator = C.get();
  }
  return CXXTokenInterpolationListExpr::Create(
      Context, Context.TokenSequenceTy, Converted, Separator, BeginLoc, EndLoc);
}

ExprResult Sema::ActOnCXXBuiltinInject(SourceLocation KwLoc,
                                       SourceLocation LParenLoc,
                                       ArrayRef<Expr *> Args,
                                       SourceLocation RParenLoc) {
  // queue_injection(tokens) or queue_injection(target_ns, tokens)
  Expr *TargetNS = nullptr;
  Expr *Operand = nullptr;
  if (Args.size() == 1) {
    Operand = Args[0];
  } else if (Args.size() == 2) {
    TargetNS = Args[0];
    Operand = Args[1];
  } else {
    llvm_unreachable("invalid number of arguments");
  }
  if (TargetNS)
    TargetNS = TryConvertTo(*this, TargetNS, TokenOpTarget::MetaInfo);
  Operand = TryConvertTo(*this, Operand, TokenOpTarget::TokenSequence);
  return CXXBuiltinInjectExpr::Create(Context, Context.VoidTy, Operand,
                                       KwLoc, LParenLoc, RParenLoc, TargetNS);
}

ExprResult Sema::ActOnCXXBuiltinReportTokens(SourceLocation KwLoc,
                                             SourceLocation LParenLoc,
                                             ArrayRef<Expr *> Args,
                                             SourceLocation RParenLoc) {
  // report_tokens(msg, tokens)
  assert(Args.size() == 2 && "expected 2 arguments");
  Expr *Msg = Args[0];
  Expr *Operand = Args[1];
  Operand = TryConvertTo(*this, Operand, TokenOpTarget::TokenSequence);

  // Process the message argument using the same rules as id/str_lit: supports
  // string literals, pointers, arrays, and user-defined types with data()/size().
  Expr *MsgSizeCall = nullptr;
  Expr *MsgDataCall = nullptr;

  if (!Msg->isTypeDependent() && !Msg->isValueDependent()) {
    QualType T = Msg->getType().getNonReferenceType();

    // String-literal / pointer / array args evaluate directly.
    if (!T->isPointerType() && !T->isArrayType()) {
      // Class type: must have data() returning const char* and size() returning
      // size_t (matching static_assert user-defined message rules).
      auto *RD = T->getAsCXXRecordDecl();
      if (!RD) {
        Diag(Msg->getExprLoc(), diag::err_user_defined_msg_invalid)
            << /*StringEvaluationContext::StaticAssert=*/0;
        return ExprError();
      }

      SourceLocation Loc = Msg->getBeginLoc();
      auto FindMember = [&](StringRef Name) -> std::optional<LookupResult> {
        DeclarationName DN = PP.getIdentifierInfo(Name);
        LookupResult R(*this, DN, Loc, Sema::LookupMemberName);
        LookupQualifiedName(R, RD);
        if (R.empty())
          return std::nullopt;
        return std::move(R);
      };
      auto Size = FindMember("size");
      auto Data = FindMember("data");
      if (!Size || !Data) {
        Diag(Loc, diag::err_user_defined_msg_missing_member_function)
            << /*StringEvaluationContext::StaticAssert=*/0
            << ((!Size && !Data) ? 2 : !Size ? 0 : 1);
        return ExprError();
      }

      auto BuildCall = [&](LookupResult &LR) -> ExprResult {
        ExprResult Ref = BuildMemberReferenceExpr(
            Msg, Msg->getType(), Loc, /*IsArrow=*/false, CXXScopeSpec(),
            SourceLocation(), nullptr, LR, nullptr, nullptr);
        if (Ref.isInvalid())
          return ExprError();
        ExprResult Call = BuildCallExpr(nullptr, Ref.get(), Loc, {}, Loc, nullptr,
                                         false, true);
        if (Call.isInvalid())
          return ExprError();
        return TemporaryMaterializationConversion(Call.get());
      };

      QualType SizeT = Context.getSizeType();
      QualType ConstCharPtr = Context.getPointerType(
          Context.getConstType(Context.CharTy));

      ExprResult SizeCall = BuildCall(*Size);
      ExprResult DataCall = BuildCall(*Data);
      if (SizeCall.isInvalid() || DataCall.isInvalid())
        return ExprError();

      ExprResult SizeConv = BuildConvertedConstantExpression(
          SizeCall.get(), SizeT, CCEKind::StaticAssertMessageSize);
      ExprResult DataConv = BuildConvertedConstantExpression(
          DataCall.get(), ConstCharPtr, CCEKind::StaticAssertMessageData);
      if (SizeConv.isInvalid() || DataConv.isInvalid()) {
        Diag(Loc, diag::err_user_defined_msg_invalid_mem_fn_ret_ty)
            << /*StringEvaluationContext::StaticAssert=*/0
            << (SizeConv.isInvalid() ? /*size*/ 0 : /*data*/ 1);
        return ExprError();
      }

      MsgSizeCall = SizeConv.get();
      MsgDataCall = DataConv.get();
    }
  }

  return CXXBuiltinReportTokensExpr::Create(Context, Context.VoidTy, Msg,
                                             MsgSizeCall, MsgDataCall, Operand,
                                             KwLoc, LParenLoc, RParenLoc);
}

ExprResult Sema::ActOnCXXBuiltinId(SourceLocation KwLoc,
                                   SourceLocation LParenLoc,
                                   ArrayRef<Expr *> Args,
                                   SourceLocation RParenLoc) {
  // For each argument, classify and (for user-defined string-like types)
  // build the size() and data() member calls so the constant evaluator
  // doesn't need Sema-level lookup. Uses the same data()/size() member
  // duck-typing rule as user-defined static_assert messages.
  SmallVector<Expr *, 4> SizeCalls(Args.size(), nullptr);
  SmallVector<Expr *, 4> DataCalls(Args.size(), nullptr);

  QualType SizeT = Context.getSizeType();
  QualType ConstCharPtr = Context.getPointerType(
      Context.getConstType(Context.CharTy));

  for (unsigned I = 0; I < Args.size(); ++I) {
    Expr *Arg = Args[I];

    // Defer to instantiation for dependent args.
    if (Arg->isTypeDependent() || Arg->isValueDependent())
      continue;

    QualType T = Arg->getType().getNonReferenceType();

    // Integer and string-literal / pointer / array args evaluate directly.
    if (T->isIntegralOrEnumerationType() || T->isPointerType() ||
        T->isArrayType())
      continue;

    // Class type: must have data() returning const char* and size() returning
    // size_t (matching static_assert user-defined message rules).
    auto *RD = T->getAsCXXRecordDecl();
    if (!RD) {
      Diag(Arg->getExprLoc(), diag::err_user_defined_msg_invalid)
          << /*StringEvaluationContext::StaticAssert=*/0;
      return ExprError();
    }

    SourceLocation Loc = Arg->getBeginLoc();
    auto FindMember = [&](StringRef Name) -> std::optional<LookupResult> {
      DeclarationName DN = PP.getIdentifierInfo(Name);
      LookupResult R(*this, DN, Loc, Sema::LookupMemberName);
      LookupQualifiedName(R, RD);
      if (R.empty())
        return std::nullopt;
      return std::move(R);
    };
    auto Size = FindMember("size");
    auto Data = FindMember("data");
    if (!Size || !Data) {
      Diag(Loc, diag::err_user_defined_msg_missing_member_function)
          << /*StringEvaluationContext::StaticAssert=*/0
          << ((!Size && !Data) ? 2 : !Size ? 0 : 1);
      return ExprError();
    }

    auto BuildCall = [&](LookupResult &LR) -> ExprResult {
      ExprResult Ref = BuildMemberReferenceExpr(
          Arg, Arg->getType(), Loc, /*IsArrow=*/false, CXXScopeSpec(),
          SourceLocation(), nullptr, LR, nullptr, nullptr);
      if (Ref.isInvalid())
        return ExprError();
      ExprResult Call = BuildCallExpr(nullptr, Ref.get(), Loc, {}, Loc, nullptr,
                                       false, true);
      if (Call.isInvalid())
        return ExprError();
      return TemporaryMaterializationConversion(Call.get());
    };

    ExprResult SizeCall = BuildCall(*Size);
    ExprResult DataCall = BuildCall(*Data);
    if (SizeCall.isInvalid() || DataCall.isInvalid())
      return ExprError();

    ExprResult SizeConv = BuildConvertedConstantExpression(
        SizeCall.get(), SizeT, CCEKind::StaticAssertMessageSize);
    ExprResult DataConv = BuildConvertedConstantExpression(
        DataCall.get(), ConstCharPtr, CCEKind::StaticAssertMessageData);
    if (SizeConv.isInvalid() || DataConv.isInvalid()) {
      Diag(Loc, diag::err_user_defined_msg_invalid_mem_fn_ret_ty)
          << /*StringEvaluationContext::StaticAssert=*/0
          << (SizeConv.isInvalid() ? /*size*/ 0 : /*data*/ 1);
      return ExprError();
    }

    SizeCalls[I] = SizeConv.get();
    DataCalls[I] = DataConv.get();
  }

  return CXXBuiltinIdExpr::Create(Context, Context.MetaTokenTy,
                                  ArrayRef<Expr *>(Args), SizeCalls, DataCalls,
                                  KwLoc, LParenLoc, RParenLoc);
}

ExprResult Sema::ActOnCXXBuiltinStrLiteral(SourceLocation KwLoc,
                                           SourceLocation LParenLoc,
                                           ArrayRef<Expr *> Args,
                                           SourceLocation RParenLoc) {
  // Same argument validation as std::meta::id, but with no first-argument
  // restriction (integers can come first since "123" is a valid literal).
  SmallVector<Expr *, 4> SizeCalls(Args.size(), nullptr);
  SmallVector<Expr *, 4> DataCalls(Args.size(), nullptr);

  QualType SizeT = Context.getSizeType();
  QualType ConstCharPtr = Context.getPointerType(
      Context.getConstType(Context.CharTy));

  for (unsigned I = 0; I < Args.size(); ++I) {
    Expr *Arg = Args[I];

    // Defer to instantiation for dependent args.
    if (Arg->isTypeDependent() || Arg->isValueDependent())
      continue;

    QualType T = Arg->getType().getNonReferenceType();

    // Integer and string-literal / pointer / array args evaluate directly.
    if (T->isIntegralOrEnumerationType() || T->isPointerType() ||
        T->isArrayType())
      continue;

    // Class type: must have data() returning const char* and size() returning
    // size_t (matching static_assert user-defined message rules).
    auto *RD = T->getAsCXXRecordDecl();
    if (!RD) {
      Diag(Arg->getExprLoc(), diag::err_user_defined_msg_invalid)
          << /*StringEvaluationContext::StaticAssert=*/0;
      return ExprError();
    }

    SourceLocation Loc = Arg->getBeginLoc();
    auto FindMember = [&](StringRef Name) -> std::optional<LookupResult> {
      DeclarationName DN = PP.getIdentifierInfo(Name);
      LookupResult R(*this, DN, Loc, Sema::LookupMemberName);
      LookupQualifiedName(R, RD);
      if (R.empty())
        return std::nullopt;
      return std::move(R);
    };
    auto Size = FindMember("size");
    auto Data = FindMember("data");
    if (!Size || !Data) {
      Diag(Loc, diag::err_user_defined_msg_missing_member_function)
          << /*StringEvaluationContext::StaticAssert=*/0
          << ((!Size && !Data) ? 2 : !Size ? 0 : 1);
      return ExprError();
    }

    auto BuildCall = [&](LookupResult &LR) -> ExprResult {
      ExprResult Ref = BuildMemberReferenceExpr(
          Arg, Arg->getType(), Loc, /*IsArrow=*/false, CXXScopeSpec(),
          SourceLocation(), nullptr, LR, nullptr, nullptr);
      if (Ref.isInvalid())
        return ExprError();
      ExprResult Call = BuildCallExpr(nullptr, Ref.get(), Loc, {}, Loc, nullptr,
                                       false, true);
      if (Call.isInvalid())
        return ExprError();
      return TemporaryMaterializationConversion(Call.get());
    };

    ExprResult SizeCall = BuildCall(*Size);
    ExprResult DataCall = BuildCall(*Data);
    if (SizeCall.isInvalid() || DataCall.isInvalid())
      return ExprError();

    ExprResult SizeConv = BuildConvertedConstantExpression(
        SizeCall.get(), SizeT, CCEKind::StaticAssertMessageSize);
    ExprResult DataConv = BuildConvertedConstantExpression(
        DataCall.get(), ConstCharPtr, CCEKind::StaticAssertMessageData);
    if (SizeConv.isInvalid() || DataConv.isInvalid()) {
      Diag(Loc, diag::err_user_defined_msg_invalid_mem_fn_ret_ty)
          << /*StringEvaluationContext::StaticAssert=*/0
          << (SizeConv.isInvalid() ? /*size*/ 0 : /*data*/ 1);
      return ExprError();
    }

    SizeCalls[I] = SizeConv.get();
    DataCalls[I] = DataConv.get();
  }

  return CXXBuiltinStrLiteralExpr::Create(Context, Context.MetaTokenTy,
                                          ArrayRef<Expr *>(Args), SizeCalls,
                                          DataCalls, KwLoc, LParenLoc,
                                          RParenLoc);
}

ExprResult Sema::ActOnCXXBuiltinTokenize(SourceLocation KwLoc,
                                         SourceLocation LParenLoc,
                                         ArrayRef<Expr *> Args,
                                         SourceLocation RParenLoc) {
  if (Args.empty()) {
    Diag(KwLoc, diag::err_typecheck_call_too_few_args_at_least)
        << 0 << 1 << 0;
    return ExprError();
  }

  // For each argument, classify and (for user-defined string-like types)
  // build the size() and data() member calls so the constant evaluator
  // doesn't need Sema-level lookup. Uses the same data()/size() member
  // duck-typing rule as user-defined static_assert messages.
  SmallVector<Expr *, 4> SizeCalls(Args.size(), nullptr);
  SmallVector<Expr *, 4> DataCalls(Args.size(), nullptr);

  QualType SizeT = Context.getSizeType();
  QualType ConstCharPtr = Context.getPointerType(
      Context.getConstType(Context.CharTy));

  for (unsigned I = 0; I < Args.size(); ++I) {
    Expr *Arg = Args[I];

    // Defer to instantiation for dependent args.
    if (Arg->isTypeDependent() || Arg->isValueDependent())
      continue;

    QualType T = Arg->getType().getNonReferenceType();

    // Integer and string-literal / pointer / array args evaluate directly.
    if (T->isIntegralOrEnumerationType() || T->isPointerType() ||
        T->isArrayType())
      continue;

    // Class type: must have data() returning const char* and size() returning
    // size_t (matching static_assert user-defined message rules).
    auto *RD = T->getAsCXXRecordDecl();
    if (!RD) {
      Diag(Arg->getExprLoc(), diag::err_user_defined_msg_invalid)
          << /*StringEvaluationContext::StaticAssert=*/0;
      return ExprError();
    }

    SourceLocation Loc = Arg->getBeginLoc();
    auto FindMember = [&](StringRef Name) -> std::optional<LookupResult> {
      DeclarationName DN = PP.getIdentifierInfo(Name);
      LookupResult R(*this, DN, Loc, Sema::LookupMemberName);
      LookupQualifiedName(R, RD);
      if (R.empty())
        return std::nullopt;
      return std::move(R);
    };
    auto Size = FindMember("size");
    auto Data = FindMember("data");
    if (!Size || !Data) {
      Diag(Loc, diag::err_user_defined_msg_missing_member_function)
          << /*StringEvaluationContext::StaticAssert=*/0
          << ((!Size && !Data) ? 2 : !Size ? 0 : 1);
      return ExprError();
    }

    auto BuildCall = [&](LookupResult &LR) -> ExprResult {
      ExprResult Ref = BuildMemberReferenceExpr(
          Arg, Arg->getType(), Loc, /*IsArrow=*/false, CXXScopeSpec(),
          SourceLocation(), nullptr, LR, nullptr, nullptr);
      if (Ref.isInvalid())
        return ExprError();
      ExprResult Call = BuildCallExpr(nullptr, Ref.get(), Loc, {}, Loc, nullptr,
                                       false, true);
      if (Call.isInvalid())
        return ExprError();
      return TemporaryMaterializationConversion(Call.get());
    };

    ExprResult SizeCall = BuildCall(*Size);
    ExprResult DataCall = BuildCall(*Data);
    if (SizeCall.isInvalid() || DataCall.isInvalid())
      return ExprError();

    ExprResult SizeConv = BuildConvertedConstantExpression(
        SizeCall.get(), SizeT, CCEKind::StaticAssertMessageSize);
    ExprResult DataConv = BuildConvertedConstantExpression(
        DataCall.get(), ConstCharPtr, CCEKind::StaticAssertMessageData);
    if (SizeConv.isInvalid() || DataConv.isInvalid()) {
      Diag(Loc, diag::err_user_defined_msg_invalid_mem_fn_ret_ty)
          << /*StringEvaluationContext::StaticAssert=*/0
          << (SizeConv.isInvalid() ? /*size*/ 0 : /*data*/ 1);
      return ExprError();
    }

    SizeCalls[I] = SizeConv.get();
    DataCalls[I] = DataConv.get();
  }

  return BuildTokenSequenceValue(CXXBuiltinTokenizeExpr::Create(
      Context, Context.TokenSequenceTy, ArrayRef<Expr *>(Args), SizeCalls,
      DataCalls, KwLoc, LParenLoc, RParenLoc));
}

ExprResult Sema::ActOnCXXBuiltinStringize(SourceLocation KwLoc,
                                          SourceLocation LParenLoc,
                                          ArrayRef<Expr *> Args,
                                          SourceLocation RParenLoc) {
  if (Args.size() != 1) {
    Diag(KwLoc, diag::err_typecheck_call_too_few_args_at_least)
        << 0 << 1 << static_cast<unsigned>(Args.size());
    return ExprError();
  }

  Expr *Operand = Args[0];

  // Handle dependent arguments.
  if (Operand->isTypeDependent() || Operand->isValueDependent()) {
    QualType ResultTy = Context.getPointerType(Context.getConstType(Context.CharTy));
    return CXXBuiltinStringizeExpr::Create(Context, ResultTy, Operand, KwLoc,
                                           LParenLoc, RParenLoc);
  }

  // The operand must be convertible to token_sequence.
  Operand = TryConvertTo(*this, Operand, TokenOpTarget::TokenSequence);

  // Result type is char const*.
  QualType ResultTy = Context.getPointerType(Context.getConstType(Context.CharTy));
  return CXXBuiltinStringizeExpr::Create(Context, ResultTy, Operand, KwLoc,
                                         LParenLoc, RParenLoc);
}

/// Returns an expression representing the result of a metafunction operating
/// on a reflection.
ExprResult Sema::ActOnCXXMetafunction(SourceLocation KwLoc,
                                      SourceLocation LParenLoc,
                                      SmallVectorImpl<Expr *> &Args,
                                      SourceLocation RParenLoc) {
  if (Args.empty()) {
    Diag(KwLoc, diag::err_metafunction_empty_args);
    return ExprError();
  }

  // Extract and validate the metafunction ID.
  Expr *FnIDArg = Args[0];
  {
    if (FnIDArg->isTypeDependent() || FnIDArg->isValueDependent())
      return ExprError();

    ExprResult FnIDArgConv = DefaultLvalueConversion(FnIDArg);
    if (FnIDArgConv.isInvalid())
      return ExprError();

    if (!FnIDArg->getType()->isIntegralOrEnumerationType()) {
      Diag(FnIDArg->getExprLoc(), diag::err_metafunction_leading_arg_type);
      return ExprError();
    }
    Args[0] = FnIDArg = FnIDArgConv.get();
  }

  // Evaluate metafunction ID as an RValue.
  Expr::EvalResult FnIDArgRV;
  {
    SmallVector<PartialDiagnosticAt, 4> Diags;
    FnIDArgRV.Diag = &Diags;

    if (!FnIDArg->EvaluateAsRValue(FnIDArgRV, Context, true)) {
      Diag(FnIDArg->getExprLoc(), diag::err_metafunction_not_constexpr);
      for (PartialDiagnosticAt PD : Diags)
        Diag(PD.first, PD.second);
      return ExprError();
    }
  }
  unsigned FnID = static_cast<unsigned>(FnIDArgRV.Val.getInt().getExtValue());

  // Look up the corresponding Metafunction object.
  const Metafunction *Metafn;
  if (Metafunction::Lookup(FnID, Metafn)) {
    Diag(FnIDArg->getExprLoc(), diag::err_unknown_metafunction);
    return ExprError();
  }

  // Validate the remaining arguments.
  if (Args.size() < Metafn->getMinArgs() + 1 ||
      Args.size() > Metafn->getMaxArgs() + 1) {
    Diag(KwLoc, diag::err_metafunction_arity)
        << (Metafn->getMinArgs() + 1)
        << (Metafn->getMaxArgs() + 1)
        << Args.size();
    return ExprError();
  }

  // Find or build a 'std::function' having a lambda with the 'Sema' object
  // (i.e., 'this') and the 'Metafunction' both captured. This will be provided
  // as a callback to evaluate the metafunction at constant evaluation time.
  const auto &ImplIt = getMetafunctionCb(FnID);

  // Return the CXXMetafunctionExpr representation.
  return BuildCXXMetafunctionExpr(KwLoc, LParenLoc, RParenLoc,
                                  FnID, ImplIt, Args);
}

const CXXMetafunctionExpr::ImplFn &Sema::getMetafunctionCb(unsigned FnID) {
  auto ImplIt = MetafunctionImplCbs.find(FnID);
  if (ImplIt == MetafunctionImplCbs.end()) {
    const Metafunction *Metafn;
    Metafunction::Lookup(FnID, Metafn);

    assert(Metafn);
    auto MetafnImpl = std::make_unique<CXXMetafunctionExpr::ImplFn>(
        std::function(
            [this, Metafn](APValue &Result,
                           CXXMetafunctionExpr::EvaluateFn EvalFn,
                           CXXMetafunctionExpr::DiagnoseFn DiagFn,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl) -> bool {
              MetaActionsImpl Actions(*this);
              return Metafn->evaluate(Result, Context, Actions, EvalFn, DiagFn,
                                      AllowInjection, ResultTy, Range, Args,
                                      ContainingDecl);
            }));
    ImplIt = MetafunctionImplCbs.try_emplace(FnID, std::move(MetafnImpl)).first;
  }

  return *ImplIt->second;
}

SpliceResult Sema::ActOnSpliceSpecifier(SourceLocation LSpliceLoc,
                                        Expr *Operand,
                                        SourceLocation RSpliceLoc) {
  return BuildSpliceSpecifier(LSpliceLoc, Operand, RSpliceLoc, nullptr);
}

SpliceResult Sema::ActOnSpliceSpecifier(SourceLocation LSpliceLoc,
                                        Expr *Operand,
                                        SourceLocation RSpliceLoc,
                                        SourceLocation LAngleLoc,
                                        ASTTemplateArgsPtr TArgsPtr,
                                        SourceLocation RAngleLoc) {
  TemplateArgumentListInfo TAListInfo;
  translateTemplateArguments(TArgsPtr, TAListInfo);

  TAListInfo.setLAngleLoc(LAngleLoc);
  TAListInfo.setRAngleLoc(RAngleLoc);

  const ASTTemplateArgumentListInfo *ASTTArgs =
      ASTTemplateArgumentListInfo::Create(Context, TAListInfo);

  return BuildSpliceSpecifier(LSpliceLoc, Operand, RSpliceLoc, ASTTArgs);
}

ExprResult Sema::ActOnCXXSpliceExpression(SourceLocation TemplateKWLoc,
                                          SpliceSpecifier *Splice,
                                          bool AllowMemberReference) {
  return BuildReflectionSpliceExpr(TemplateKWLoc, Splice, AllowMemberReference);
}

TypeResult Sema::ActOnCXXSpliceTypeSpecifier(SourceLocation TypenameLoc,
                                             SpliceSpecifier *Splice,
                                             bool Complain) {
  TypeLocBuilder TLB;
  QualType SpliceTy = BuildReflectionSpliceTypeLoc(TLB, TypenameLoc, Splice,
                                                   Complain);
  if (SpliceTy.isNull())
    return TypeError();
  return CreateParsedType(SpliceTy, TLB.getTypeSourceInfo(Context, SpliceTy));
}

DeclResult Sema::ActOnCXXSpliceExpectingNamespace(SpliceSpecifier *Splice) {
  assert(!Splice->isSpecialization() &&
         "splice-specialization-specifier cannot represent a namespace");

  return BuildReflectionSpliceNamespace(Splice);
}

bool Sema::ActOnCXXSpliceScopeSpecifier(CXXScopeSpec &SS,
                                        SourceLocation TemplateKWLoc,
                                        SpliceSpecifier *Splice,
                                        SourceLocation ColonColonLoc) {
  assert(SS.isEmpty() && "splice must be leading component of NNS");

  // A constant operand with dependent template arguments designates a
  // dependent specialization of a known template. Represent that as a type
  // nested-name-specifier so it is treated as a dependent scope rather than a
  // non-dependent splice scope with no declaration context.
  if (Splice->isSpecialization() &&
      toSpliceSpecifierDependence(Splice->getOperand()->getDependence()) ==
          SpliceSpecifierDependence::None &&
      Splice->getDependence() != SpliceSpecifierDependence::None) {
    TypeLocBuilder TLB;
    QualType T = BuildReflectionSpliceTypeLoc(TLB, SourceLocation(), Splice,
                                              /*Complain=*/true);
    if (T.isNull())
      return true;
    SS.Make(Context, TLB.getTypeSourceInfo(Context, T)->getTypeLoc(),
            ColonColonLoc);
    return false;
  }

  auto *DC = TryFindDeclContextOf(Splice);
  if (Splice->getDependence() == SpliceSpecifierDependence::None && !DC)
    return true;

  SS.MakeSpliceScopeSpecifier(Context, TemplateKWLoc, Splice, ColonColonLoc);
  return false;
}

Decl *Sema::ActOnConstevalBlockDeclaration(SourceLocation ConstevalLoc,
                                           Expr *EvaluatingExpr) {
  return BuildConstevalBlockDeclaration(ConstevalLoc, EvaluatingExpr);
}

// The Rewrite-kind substitution that maps a source declaration's template
// parameters to their already-cloned counterparts: one level per parameter
// list, innermost first (a nested template template parameter list, then
// the list enclosing it).
static MultiLevelTemplateArgumentList
clonedParameterRewrite(ArrayRef<ArrayRef<TemplateArgument>> Levels) {
  MultiLevelTemplateArgumentList Args;
  Args.setKind(TemplateSubstitutionKind::Rewrite);
  for (ArrayRef<TemplateArgument> Level : Levels)
    Args.addOuterTemplateArguments(Level);
  return Args;
}

// One level of the constraint-space substitution for a clone: an argument
// list with the declaration it substitutes into (ordinary Specialization
// kind, since the enclosing specializations' arguments are concrete values
// that Rewrite-kind substitution cannot carry).
struct ConstraintSubstLevel {
  Decl *AssociatedDecl;
  ArrayRef<TemplateArgument> Args;
};

// Collects the template arguments of every class template specialization
// enclosing the given source member, innermost first. A member of an
// instantiated class keeps its *constraint* expressions unsubstituted, in
// the pattern's depth space: its own parameters one depth below each
// enclosing class's, whose parameters the expressions still reference.
// Constraint checking on the source compensates by supplying these
// arguments as outer levels; a clone leaves that machinery behind, so it
// must bake them in when substituting the source's constraints (and only
// the constraints -- the rest of the source declaration is already in the
// instantiated, depth-0 space).
static void collectSourceConstraintOuterLevels(
    const Decl *SourceMember, SmallVectorImpl<ConstraintSubstLevel> &Levels) {
  for (const DeclContext *Ctx = SourceMember->getDeclContext(); Ctx;
       Ctx = Ctx->getParent()) {
    if (auto *SD = dyn_cast<ClassTemplateSpecializationDecl>(
            const_cast<DeclContext *>(Ctx)))
      Levels.push_back({SD, SD->getTemplateInstantiationArgs().asArray()});
    if (!isa<CXXRecordDecl>(Ctx))
      break;
  }
}

// Builds the constraint-space substitution from its levels, innermost
// first: the cloned parameters (at the source pattern's own depth), then
// the source's enclosing specializations' arguments below them.
static MultiLevelTemplateArgumentList
clonedConstraintSubst(ArrayRef<ConstraintSubstLevel> Levels) {
  MultiLevelTemplateArgumentList Args;
  for (const ConstraintSubstLevel &Level : Levels)
    Args.addOuterTemplateArguments(Level.AssociatedDecl, Level.Args,
                                   /*Final=*/false);
  return Args;
}

// Clones one template parameter for an injected declaration description
// (std::meta::declaration_of), renaming it per the description's naming
// policy and remapping references to earlier parameters through 'Levels'
// (see clonedParameterRewrite). Follows the recipe of CTAD deduction-guide
// synthesis. 'ConstraintLevels' is the complete constraint-space
// substitution, innermost first (see clonedConstraintSubst); its innermost
// level's Args are expected to match Levels' innermost (the parameters
// cloned so far).
static NamedDecl *transformClonedTemplateParam(
    Sema &SemaRef, DeclContext *DC, NamedDecl *Param,
    ArrayRef<ArrayRef<TemplateArgument>> Levels,
    ArrayRef<ConstraintSubstLevel> ConstraintLevels, unsigned NewIndex,
    IdentifierInfo *NewName, SourceLocation Loc, unsigned NewDepth = 0,
    bool KeepDefaults = true) {
  ASTContext &C = SemaRef.Context;
  MultiLevelTemplateArgumentList Args = clonedParameterRewrite(Levels);

  if (auto *TTP = dyn_cast<TemplateTypeParmDecl>(Param)) {
    auto *NewTTP = TemplateTypeParmDecl::Create(
        C, DC, Loc, Loc, NewDepth, NewIndex, NewName,
        TTP->wasDeclaredWithTypename(), TTP->isParameterPack(),
        TTP->hasTypeConstraint(), TTP->getNumExpansionParameters());
    if (const auto *TC = TTP->getTypeConstraint()) {
      // The type-constraint lives in the source pattern's depth space, not
      // the instantiated member's: substitute it against the cloned
      // parameters *and* the enclosing specializations' arguments, so the
      // clone's constraint is self-contained. EvaluateConstraint=true here
      // means "substitute now rather than defer" -- the rebuilt constraint
      // still names the new parameter, so nothing is eagerly satisfied.
      MultiLevelTemplateArgumentList CArgs =
          clonedConstraintSubst(ConstraintLevels);
      SemaRef.SubstTypeConstraint(NewTTP, TC, CArgs,
                                  /*EvaluateConstraint=*/true);
    }
    if (KeepDefaults && TTP->hasDefaultArgument()) {
      TemplateArgumentLoc InstantiatedDefaultArg;
      if (!SemaRef.SubstTemplateArgument(
              TTP->getDefaultArgument(), Args, InstantiatedDefaultArg,
              TTP->getDefaultArgumentLoc(), TTP->getDeclName()))
        NewTTP->setDefaultArgument(C, InstantiatedDefaultArg);
    }
    SemaRef.CurrentInstantiationScope->InstantiatedLocal(TTP, NewTTP);
    // The bound may name the parameter itself, so it is transformed after.
    if (TypeSourceInfo *Bound = TTP->getBoundTypeSourceInfo())
      if (TypeSourceInfo *NewBound = SemaRef.SubstType(
              Bound, Args, TTP->getLocation(), TTP->getDeclName()))
        NewTTP->setBound(NewBound);
    return NewTTP;
  }

  if (auto *NTTP = dyn_cast<NonTypeTemplateParmDecl>(Param)) {
    if (NTTP->isExpandedParameterPack())
      return nullptr;

    TypeSourceInfo *NewTSI = SemaRef.SubstType(
        NTTP->getTypeSourceInfo(), Args, NTTP->getLocation(),
        NTTP->getDeclName());
    if (!NewTSI)
      return nullptr;
    QualType NewT =
        SemaRef.CheckNonTypeTemplateParameterType(NewTSI, NTTP->getLocation());
    if (NewT.isNull())
      return nullptr;

    auto *NewNTTP = NonTypeTemplateParmDecl::Create(
        C, DC, Loc, Loc, NewDepth, NewIndex, NewName, NewT,
        NTTP->isParameterPack(), NewTSI);

    if (AutoTypeLoc AutoLoc =
            NewTSI->getTypeLoc().getContainedAutoTypeLoc();
        AutoLoc && AutoLoc.isConstrained()) {
      SourceLocation EllipsisLoc;
      if (auto *Constraint = dyn_cast_if_present<CXXFoldExpr>(
              NTTP->getPlaceholderTypeConstraint()))
        EllipsisLoc = Constraint->getEllipsisLoc();
      if (SemaRef.AttachTypeConstraint(AutoLoc, /*NewConstrainedParm=*/NewNTTP,
                                       /*OrigConstrainedParm=*/NTTP,
                                       EllipsisLoc))
        return nullptr;
    }

    if (KeepDefaults && NTTP->hasDefaultArgument()) {
      TemplateArgumentLoc InstantiatedDefaultArg;
      if (!SemaRef.SubstTemplateArgument(
              NTTP->getDefaultArgument(), Args, InstantiatedDefaultArg,
              NTTP->getDefaultArgumentLoc(), NTTP->getDeclName()))
        NewNTTP->setDefaultArgument(C, InstantiatedDefaultArg);
    }
    SemaRef.CurrentInstantiationScope->InstantiatedLocal(NTTP, NewNTTP);
    return NewNTTP;
  }

  // Template template parameters: the nested parameter list is cloned too.
  // Its names keep their spelling (they are a separate scope and do not
  // participate in forwarding), but its parameters' types, constraints and
  // defaults can refer to the enclosing list's parameters -- which are being
  // renamed and reindexed -- and they live one depth below them.
  if (auto *TTPD = dyn_cast<TemplateTemplateParmDecl>(Param)) {
    if (TTPD->isExpandedParameterPack())
      return nullptr;

    TemplateParameterList *OldTPL = TTPD->getTemplateParameters();
    SmallVector<NamedDecl *, 4> NestedParams;
    SmallVector<TemplateArgument, 4> NestedArgs;
    for (unsigned I = 0, N = OldTPL->size(); I != N; ++I) {
      // Earlier parameters of this list (innermost), then the enclosing
      // lists. NestedArgs is read before it grows.
      SmallVector<ArrayRef<TemplateArgument>, 4> NestedLevels;
      NestedLevels.push_back(NestedArgs);
      NestedLevels.append(Levels.begin(), Levels.end());
      NamedDecl *OldNested = OldTPL->getParam(I);
      SmallVector<ConstraintSubstLevel, 8> NestedCLevels;
      NestedCLevels.push_back({TTPD, NestedArgs});
      NestedCLevels.append(ConstraintLevels.begin(), ConstraintLevels.end());
      NamedDecl *NewNested = transformClonedTemplateParam(
          SemaRef, DC, OldNested, NestedLevels, NestedCLevels, I,
          OldNested->getIdentifier(), Loc, NewDepth + 1, /*KeepDefaults=*/true);
      if (!NewNested)
        return nullptr;
      NestedArgs.push_back(C.getInjectedTemplateArg(NewNested));
      NestedParams.push_back(NewNested);
    }
    Expr *NestedRC = nullptr;
    if (Expr *OldRC = OldTPL->getRequiresClause()) {
      SmallVector<ConstraintSubstLevel, 8> NestedCLevels;
      NestedCLevels.push_back({TTPD, NestedArgs});
      NestedCLevels.append(ConstraintLevels.begin(), ConstraintLevels.end());
      MultiLevelTemplateArgumentList RCArgs =
          clonedConstraintSubst(NestedCLevels);
      ExprResult R =
          SemaRef.SubstConstraintExprWithoutSatisfaction(OldRC, RCArgs);
      if (R.isInvalid())
        return nullptr;
      NestedRC = R.get();
    }
    TemplateParameterList *NewTPL = TemplateParameterList::Create(
        C, OldTPL->getTemplateLoc(), OldTPL->getLAngleLoc(), NestedParams,
        OldTPL->getRAngleLoc(), NestedRC);

    auto *NewTTPD = TemplateTemplateParmDecl::Create(
        C, DC, Loc, NewDepth, NewIndex, TTPD->isParameterPack(), NewName,
        TTPD->templateParameterKind(), TTPD->wasDeclaredWithTypename(),
        NewTPL);
    if (KeepDefaults && TTPD->hasDefaultArgument()) {
      TemplateArgumentLoc InstantiatedDefaultArg;
      if (!SemaRef.SubstTemplateArgument(
              TTPD->getDefaultArgument(), Args, InstantiatedDefaultArg,
              TTPD->getDefaultArgumentLoc(), TTPD->getDeclName()))
        NewTTPD->setDefaultArgument(C, InstantiatedDefaultArg);
    }
    SemaRef.CurrentInstantiationScope->InstantiatedLocal(TTPD, NewTTPD);
    return NewTTPD;
  }

  return nullptr;
}

bool Sema::ActOnInjectedTemplateParameters(
    Scope *S, TemplateParamListSpec *TPS, unsigned Depth, SourceLocation Loc,
    SmallVectorImpl<NamedDecl *> &TemplateParams) {
  FunctionDeclSpec *Spec = TPS->Spec;

  TemplateParameterList *OldTPL = nullptr;
  if (auto *CTD = dyn_cast<ClassTemplateDecl>(Spec->Source))
    OldTPL = CTD->getTemplateParameters();
  else if (auto *FTD = dyn_cast<FunctionTemplateDecl>(Spec->Source))
    OldTPL = FTD->getTemplateParameters();
  if (!OldTPL) {
    Diag(Loc, diag::err_decl_spec_wrong_context);
    return true;
  }

  // Clone the source's parameters at the *destination's* depth and starting
  // position (the fragment can follow written parameters), renaming per the
  // description and remapping references to earlier cloned parameters --
  // the same Rewrite-substitution recipe as function-head cloning. Note the
  // source's own requires-clause is not carried: it constrains the
  // *primary's* arguments, and any actual specialization the injected
  // declaration could match already satisfies it.
  // Substitution needs a code-synthesis context even outside any
  // instantiation (a namespace-scope fragment): the same one CTAD's guide
  // synthesis uses, as the function-declaration path does.
  LocalInstantiationScope InstScope(*this);
  InstantiatingTemplate BDG(*this, Loc, cast<TemplateDecl>(Spec->Source),
                            InstantiatingTemplate::BuildingDeductionGuidesTag{});
  if (BDG.isInvalid())
    return true;

  SmallVector<ConstraintSubstLevel, 4> SrcOuterLevels;
  collectSourceConstraintOuterLevels(cast<Decl>(Spec->Source), SrcOuterLevels);

  SmallVector<TemplateArgument, 8> NewParamArgs;
  unsigned StartIndex = TemplateParams.size();
  for (unsigned I = 0, N = OldTPL->size(); I != N; ++I) {
    // Read before NewParamArgs grows.
    ArrayRef<TemplateArgument> Cloned = NewParamArgs;
    SmallVector<ConstraintSubstLevel, 8> CLevels;
    CLevels.push_back({cast<Decl>(Spec->Source), Cloned});
    CLevels.append(SrcOuterLevels.begin(), SrcOuterLevels.end());
    IdentifierInfo *NewName = &Context.Idents.get(
        Spec->TemplateParameterPrefix + std::to_string(I));
    NamedDecl *NewParam = transformClonedTemplateParam(
        *this, CurContext, OldTPL->getParam(I), Cloned, CLevels,
        StartIndex + I, NewName, Loc, Depth, TPS->KeepDefaults);
    if (!NewParam) {
      Diag(Loc, diag::err_decl_spec_clone_failed)
          << cast<NamedDecl>(Spec->Source);
      return true;
    }
    NewParamArgs.push_back(Context.getInjectedTemplateArg(NewParam));
    // Make the new parameter visible to the rest of the template
    // declaration being parsed.
    if (NewParam->getDeclName())
      PushOnScopeChains(NewParam, S);
    TemplateParams.push_back(NewParam);
  }
  return false;
}

Expr *Sema::ActOnReinterpolation(Expr *E) {
  auto *DRE = dyn_cast<DeclRefExpr>(E);
  if (!DRE || DRE->isValueDependent())
    return E;
  auto *OVE = new (Context)
      OpaqueValueExpr(DRE->getExprLoc(), Context.MetaInfoTy, VK_PRValue);
  return ConstantExpr::Create(
      Context, OVE, APValue(ReflectionKind::Declaration, DRE->getDecl()));
}

NamedDecl *Sema::ActOnInjectedFunctionDeclSpec(Scope *S, FunctionDeclSpec *Spec,
                                               AccessSpecifier AS,
                                               SourceLocation Loc) {
  auto *RD = dyn_cast<CXXRecordDecl>(CurContext);
  if (!RD || !RD->isBeingDefined()) {
    Diag(Loc, diag::err_decl_spec_wrong_context);
    return nullptr;
  }

  if (isa<ClassTemplateDecl>(Spec->Source)) {
    Diag(Loc, diag::err_decl_spec_wrong_context);
    return nullptr;
  }

  auto *SrcFTD = dyn_cast<FunctionTemplateDecl>(Spec->Source);
  auto *SrcMD = cast<CXXMethodDecl>(Spec->Source->getAsFunction());
  const auto *SrcProto = SrcMD->getType()->castAs<FunctionProtoType>();

  auto Fail = [&]() -> NamedDecl * {
    Diag(Loc, diag::err_decl_spec_clone_failed) << SrcMD;
    return nullptr;
  };

  LocalInstantiationScope InstScope(*this);
  std::optional<InstantiatingTemplate> BDG;
  if (SrcFTD) {
    BDG.emplace(*this, Loc, SrcFTD,
                InstantiatingTemplate::BuildingDeductionGuidesTag{});
    if (BDG->isInvalid())
      return nullptr;
  }

  // The source's constraint expressions (type-constraints, the template
  // head's requires-clause, the trailing requires-clause) are left
  // unsubstituted when a member of a class template is instantiated, so
  // they are still written in the pattern's depth space and reference the
  // enclosing class's parameters. The source relies on constraint checking
  // to supply the enclosing specialization's arguments; the clone cannot
  // (its own enclosing class is unrelated), so bake them in now.
  SmallVector<ConstraintSubstLevel, 4> SrcOuterLevels;
  collectSourceConstraintOuterLevels(SrcMD, SrcOuterLevels);

  // Clone the template head, renaming each parameter and remapping
  // references to earlier parameters (Rewrite-kind substitution, as CTAD
  // deduction-guide synthesis does).
  MultiLevelTemplateArgumentList Args;
  Args.setKind(TemplateSubstitutionKind::Rewrite);
  TemplateParameterList *NewTPL = nullptr;
  // Referenced by 'Args' beyond the block below; must outlive it.
  SmallVector<TemplateArgument, 8> NewParamArgs;
  if (SrcFTD) {
    TemplateParameterList *OldTPL = SrcFTD->getTemplateParameters();
    SmallVector<NamedDecl *, 8> NewParams;
    for (unsigned I = 0, N = OldTPL->size(); I != N; ++I) {
      // Read before NewParamArgs grows.
      ArrayRef<TemplateArgument> Cloned = NewParamArgs;
      SmallVector<ConstraintSubstLevel, 8> CLevels;
      CLevels.push_back({SrcFTD, Cloned});
      CLevels.append(SrcOuterLevels.begin(), SrcOuterLevels.end());
      IdentifierInfo *NewName = &Context.Idents.get(
          Spec->TemplateParameterPrefix + std::to_string(I));
      NamedDecl *NewParam = transformClonedTemplateParam(
          *this, RD, OldTPL->getParam(I), Cloned, CLevels, I, NewName, Loc);
      if (!NewParam)
        return Fail();
      NewParamArgs.push_back(Context.getInjectedTemplateArg(NewParam));
      NewParams.push_back(NewParam);
    }
    Args.addOuterTemplateArguments(NewParamArgs);

    Expr *NewRC = nullptr;
    if (Expr *OldRC = OldTPL->getRequiresClause()) {
      SmallVector<ConstraintSubstLevel, 8> CLevels;
      CLevels.push_back({SrcFTD, NewParamArgs});
      CLevels.append(SrcOuterLevels.begin(), SrcOuterLevels.end());
      MultiLevelTemplateArgumentList CArgs = clonedConstraintSubst(CLevels);
      ExprResult R = SubstConstraintExprWithoutSatisfaction(OldRC, CArgs);
      if (R.isInvalid())
        return Fail();
      NewRC = R.get();
    }
    NewTPL = TemplateParameterList::Create(Context, Loc, Loc, NewParams, Loc,
                                           NewRC);
  }

  // A macro (make_macro) takes its object through an explicit object
  // parameter 'self' of type 'Self&&': a template parameter appended to the
  // head (after the source's own, so explicit template arguments still mean
  // what they did), making a non-template source a template.
  TemplateTypeParmDecl *SelfParam = nullptr;
  if (Spec->MarkMacro) {
    SmallVector<NamedDecl *, 8> Params;
    Expr *RC = nullptr;
    if (NewTPL) {
      Params.append(NewTPL->begin(), NewTPL->end());
      RC = NewTPL->getRequiresClause();
    }
    SelfParam = TemplateTypeParmDecl::Create(
        Context, RD, Loc, Loc, /*Depth=*/0, /*Index=*/Params.size(),
        &Context.Idents.get(Spec->TemplateParameterPrefix + "Self"),
        /*Typename=*/false, /*ParameterPack=*/false);
    Params.push_back(SelfParam);
    NewTPL = TemplateParameterList::Create(Context, Loc, Loc, Params, Loc, RC);
  }

  // Clone the function parameters with new names.
  SmallVector<ParmVarDecl *, 8> NewParms;
  SmallVector<QualType, 8> NewParamTys;
  bool KeepsPatternDefaults = false;
  for (unsigned I = 0, N = SrcMD->getNumParams(); I != N; ++I) {
    ParmVarDecl *OldParm = SrcMD->getParamDecl(I);
    TypeSourceInfo *NewTSI = OldParm->getTypeSourceInfo();
    if (SrcFTD) {
      NewTSI = SubstType(NewTSI, Args, Loc, OldParm->getDeclName());
      if (!NewTSI)
        return Fail();
    }
    IdentifierInfo *NewName =
        &Context.Idents.get(Spec->ParameterPrefix + std::to_string(I));
    // Arrays and functions adjust to pointers, as for any declared parameter;
    // the written form is preserved in the type source info.
    QualType AdjustedTy = Context.getAdjustedParameterType(NewTSI->getType());
    auto *NewParm = ParmVarDecl::Create(Context, CurContext, Loc, Loc, NewName,
                                        AdjustedTy, NewTSI, SC_None,
                                        /*DefArg=*/nullptr);
    NewParm->setScopeInfo(0, I);

    Expr *OldDefault = nullptr;
    if (OldParm->hasUninstantiatedDefaultArg())
      OldDefault = OldParm->getUninstantiatedDefaultArg();
    else if (OldParm->hasUnparsedDefaultArg())
      return Fail();
    else if (OldParm->hasDefaultArg())
      OldDefault = OldParm->getDefaultArg();
    if (OldDefault) {
      if (OldParm->hasUninstantiatedDefaultArg()) {
        // An uninstantiated default is the *pattern's* expression, which
        // the source member (a member of a class template specialization)
        // instantiates only when a call uses it. The clone does the same --
        // see Sema::InstantiateDefaultArgument, which resolves it against
        // the source specialization. Instantiating it now would turn an
        // unused, invalid default into an error and move its point of
        // instantiation.
        NewParm->setUninstantiatedDefaultArg(OldDefault);
        KeepsPatternDefaults = true;
      } else if (SrcFTD) {
        ExprResult R = SubstExpr(OldDefault, Args);
        if (R.isInvalid())
          return Fail();
        NewParm->setDefaultArg(R.get());
      } else {
        NewParm->setDefaultArg(OldDefault);
      }
    }

    CurrentInstantiationScope->InstantiatedLocal(OldParm, NewParm);
    NewParms.push_back(NewParm);
    NewParamTys.push_back(AdjustedTy);
  }

  QualType SelfTy;
  if (SelfParam) {
    SelfTy =
        Context.getTemplateTypeParmType(0, SelfParam->getIndex(),
                                        /*ParameterPack=*/false, SelfParam);
    QualType ObjTy = Context.getRValueReferenceType(SelfTy);
    auto *Self = ParmVarDecl::Create(
        Context, CurContext, Loc, Loc, &Context.Idents.get("self"), ObjTy,
        Context.getTrivialTypeSourceInfo(ObjTy, Loc), SC_None,
        /*DefArg=*/nullptr);
    Self->setExplicitObjectParameterLoc(Loc);
    // Not written by the user: an expansion that ignores it isn't a mistake.
    Self->addAttr(UnusedAttr::CreateImplicit(Context));
    NewParms.insert(NewParms.begin(), Self);
    NewParamTys.insert(NewParamTys.begin(), ObjTy);
    for (unsigned I = 0, N = NewParms.size(); I != N; ++I)
      NewParms[I]->setScopeInfo(0, I);
  }

  // The return type, remapped for the new head. (A macro's is the macro
  // return type: its body produces the expansion.)
  QualType NewRet = SrcProto->getReturnType();
  if (SrcFTD) {
    NewRet = SubstType(NewRet, Args, Loc, DeclarationName());
    if (NewRet.isNull())
      return Fail();
  }
  if (Spec->MarkMacro) {
    NewRet = getMacroReturnType();
    if (NewRet.isNull())
      return Fail();
  }

  // The prototype keeps the source's cv/ref-qualifiers but deliberately not
  // its exception specification: the new body has its own exception
  // behavior, and silently cloning noexcept would be a correctness trap.
  FunctionProtoType::ExtProtoInfo EPI = SrcProto->getExtProtoInfo();
  EPI.ExceptionSpec = FunctionProtoType::ExceptionSpecInfo();
  // ... unless the description was transformed with make_noexcept.
  if (Spec->MarkNoexcept)
    EPI.ExceptionSpec = FunctionProtoType::ExceptionSpecInfo(EST_BasicNoexcept);
  // ... and declared const if the description was transformed with
  // make_const.
  if (Spec->MarkConst)
    EPI.TypeQuals.addConst();
  // A macro has an explicit object parameter instead of qualifiers (they
  // become constraints on it, below), and no exception specification.
  Qualifiers MacroObjectQuals = EPI.TypeQuals;
  RefQualifierKind MacroObjectRef = EPI.RefQualifier;
  if (Spec->MarkMacro) {
    EPI.TypeQuals = Qualifiers();
    EPI.RefQualifier = RQ_None;
    EPI.ExceptionSpec = FunctionProtoType::ExceptionSpecInfo();
  }
  QualType NewFT = Context.getFunctionType(NewRet, NewParamTys, EPI);
  TypeSourceInfo *NewFTSI = Context.getTrivialTypeSourceInfo(NewFT, Loc);
  if (auto ProtoLoc =
          NewFTSI->getTypeLoc().IgnoreParens().getAs<FunctionProtoTypeLoc>())
    for (unsigned I = 0, N = NewParms.size(); I != N; ++I)
      ProtoLoc.setParam(I, NewParms[I]);

  // The trailing requires-clause; it may reference the (remapped) template
  // and function parameters, and -- like every constraint of a member of an
  // instantiated class -- the enclosing class's parameters, still in the
  // pattern's depth space.
  AssociatedConstraint NewTRC;
  if (const AssociatedConstraint &OldTRC = SrcMD->getTrailingRequiresClause()) {
    if (SrcFTD || !SrcOuterLevels.empty()) {
      SmallVector<ConstraintSubstLevel, 8> CLevels;
      if (SrcFTD)
        CLevels.push_back({SrcFTD, NewParamArgs});
      CLevels.append(SrcOuterLevels.begin(), SrcOuterLevels.end());
      MultiLevelTemplateArgumentList CArgs = clonedConstraintSubst(CLevels);
      ExprResult R = SubstConstraintExprWithoutSatisfaction(
          const_cast<Expr *>(OldTRC.ConstraintExpr), CArgs);
      if (R.isInvalid())
        return Fail();
      NewTRC = AssociatedConstraint(R.get(), OldTRC.ArgPackSubstIndex);
    } else {
      NewTRC = OldTRC;
    }
  }

  // A macro's object parameter accepts what the source's implicit object
  // parameter would: a non-const member function is not selected for a const
  // object, an '&'-qualified one not for an rvalue, an '&&'-qualified one not
  // for an lvalue.
  if (Spec->MarkMacro) {
    auto Trait = [&](TypeTrait TT, QualType T) -> Expr * {
      return TypeTraitExpr::Create(Context, Context.BoolTy, Loc, TT,
                                   {Context.getTrivialTypeSourceInfo(T, Loc)},
                                   Loc, false);
    };
    auto Not = [&](Expr *E) -> Expr * {
      return UnaryOperator::Create(
          Context, new (Context) ParenExpr(Loc, Loc, E), UO_LNot,
          Context.BoolTy, VK_PRValue, OK_Ordinary, Loc, false,
          FPOptionsOverride());
    };
    SmallVector<Expr *, 2> Conjuncts;
    bool Const = MacroObjectQuals.hasConst();
    if (!Const) {
      QualType Referent = BuildUnaryTransformType(
          SelfTy, UnaryTransformType::RemoveReference, Loc);
      Conjuncts.push_back(Not(Trait(UTT_IsConst, Referent)));
    }
    if (MacroObjectRef == RQ_LValue && !Const)
      Conjuncts.push_back(Trait(UTT_IsLvalueReference, SelfTy));
    if (MacroObjectRef == RQ_RValue)
      Conjuncts.push_back(Not(Trait(UTT_IsLvalueReference, SelfTy)));
    Expr *Constraint =
        NewTRC ? const_cast<Expr *>(NewTRC.ConstraintExpr) : nullptr;
    for (Expr *C : Conjuncts) {
      Expr *Paren = new (Context) ParenExpr(Loc, Loc, C);
      Constraint =
          Constraint
              ? BinaryOperator::Create(
                    Context, new (Context) ParenExpr(Loc, Loc, Constraint),
                    Paren, BO_LAnd, Context.BoolTy, VK_PRValue, OK_Ordinary,
                    Loc, FPOptionsOverride())
              : Paren;
    }
    if (Constraint)
      NewTRC = AssociatedConstraint(Constraint);
  }

  DeclarationName Name = SrcMD->getDeclName();
  if (Spec->Name)
    Name = DeclarationName(&Context.Idents.get(*Spec->Name));
  else if (Spec->NameOperator != OO_None)
    Name = Context.DeclarationNames.getCXXOperatorName(Spec->NameOperator);

  auto *Method = CXXMethodDecl::Create(
      Context, RD, Loc, DeclarationNameInfo(Name, Loc), NewFT, NewFTSI, SC_None,
      SrcMD->UsesFPIntrin(), /*isInline=*/true,
      Spec->MarkMacro ? ConstexprSpecKind::Consteval
                      : SrcMD->getConstexprKind(),
      Loc, NewTRC);
  if (Spec->MarkMacro)
    Method->addAttr(ExpressionMacroAttr::CreateImplicit(Context, Loc));
  for (ParmVarDecl *P : NewParms)
    P->setOwningFunction(Method);
  Method->setParams(NewParms);
  Method->setAccess(AS);
  Method->setLexicalDeclContext(CurContext);
  if (KeepsPatternDefaults)
    ClonedDeclarationSources[Method] = SrcMD;

  // A clone with the same name and signature as an inherited virtual
  // implicitly overrides it (that is how mock<Interface> implements an
  // abstract base). Register the overrides as an ordinary declaration
  // would, and enforce a make_override transformation like a written
  // 'override' specifier.
  if (!NewTPL) {
    AddOverriddenMethods(RD, Method);
    if (Spec->MarkOverride)
      Method->addAttr(OverrideAttr::Create(Context, Loc));
    CheckOverrideControl(Method);
  }

  NamedDecl *Introduced = Method;
  if (NewTPL) {
    auto *NewFTD = FunctionTemplateDecl::Create(Context, RD, Loc, Name, NewTPL,
                                                Method);
    Method->setDescribedFunctionTemplate(NewFTD);
    NewFTD->setAccess(AS);
    NewFTD->setLexicalDeclContext(CurContext);
    Introduced = NewFTD;
  }

  // Renamed to an operator: it must be a valid declaration of one, as a
  // written one would have to be.
  // (That check diagnoses what's wrong.)
  if (Spec->NameOperator != OO_None &&
      CheckOverloadedOperatorDeclaration(Method)) {
    Method->setInvalidDecl();
    return nullptr;
  }

  // As for any declaration (see CheckFunctionDeclaration): a placeholder
  // return type of a templated function is dependent until the definition is
  // instantiated. (A clone of a member template with a deduced return type,
  // say a generic lambda's call operator, is one.)
  if (getLangOpts().CPlusPlus14 && Method->isDependentContext() &&
      Method->getReturnType()->isUndeducedType()) {
    const auto *FPT = Method->getType()->castAs<FunctionProtoType>();
    Method->setType(
        Context.getFunctionType(SubstAutoTypeDependent(FPT->getReturnType()),
                                FPT->getParamTypes(), FPT->getExtProtoInfo()));
  }

  PushOnScopeChains(Introduced, S, /*AddToContext=*/true);
  return Introduced;
}

const FunctionDecl *
Sema::getClonedDeclarationSource(const FunctionDecl *FD) const {
  // The clone itself, a specialization of a clone template, or an
  // instantiation of a clone declared in a class template.
  for (const FunctionDecl *D = FD; D;) {
    auto It = ClonedDeclarationSources.find(D->getCanonicalDecl());
    if (It != ClonedDeclarationSources.end())
      return It->second;
    const FunctionDecl *Next = nullptr;
    if (const FunctionTemplateDecl *Primary = D->getPrimaryTemplate())
      Next = Primary->getTemplatedDecl();
    else
      Next = D->getTemplateInstantiationPattern(/*ForDefinition=*/false);
    if (Next == D)
      break;
    D = Next;
  }
  return nullptr;
}

ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     SourceLocation OperandLoc, QualType T) {
  if (auto *UT = dyn_cast<UsingType>(T)) {
    if (isTransparentUsingShadow(*this, UT->getDecl()))
      T = Context.getQualifiedType(UT->desugar(), T.getLocalQualifiers());
    else if (Context.getLangOpts().EntityProxyReflection)
      return BuildCXXReflectExpr(OperatorLoc, OperandLoc, UT->getDecl());
    else {
      Diag(OperandLoc, diag::err_reflect_using_declarator);
      return ExprError();
    }
  }

  if (auto *STTPTy = T->getAs<SubstTemplateTypeParmType>())
    T = STTPTy->getReplacementType().getCanonicalType();

  APValue RV(ReflectionKind::Type, T.getAsOpaquePtr());
  return CXXReflectExpr::Create(Context, OperatorLoc, OperandLoc, RV);
}

// The reflection of the overload set these candidates form, if they are all
// functions and function templates (P2996 ext): the set as lookup found it
// here. Otherwise, a null expression.
static Expr *BuildOverloadSetReflection(Sema &S, SourceLocation OperatorLoc,
                                        SourceRange OperandRange,
                                        ArrayRef<NamedDecl *> Candidates) {
  for (NamedDecl *ND : Candidates)
    if (!isa<FunctionDecl, FunctionTemplateDecl>(ND->getUnderlyingDecl()))
      return nullptr;
  return CXXReflectExpr::Create(
      S.Context, OperatorLoc, OperandRange,
      makeOverloadSetReflection(S.Context, Candidates));
}

// TODO(P2996): Capture whole SourceRange of declaration naming.
ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     SourceLocation OperandLoc, Decl *D) {
  // This case can happen after transforming a dependent reflection naming a
  // using-declarator.
  if (auto *UD = dyn_cast<UsingDecl>(D)) {
    if (UD->shadow_size() > 1) {
      SmallVector<NamedDecl *, 8> Candidates(UD->shadows());
      if (Expr *E = BuildOverloadSetReflection(
              *this, OperatorLoc, SourceRange(OperandLoc, OperandLoc),
              Candidates))
        return E;
      Diag(OperandLoc, diag::err_reflect_overload_set);
      return ExprError();
    }
    D = *UD->shadow_begin();
  }

  if (auto *USD = dyn_cast<UsingShadowDecl>(D);
      USD && isTransparentUsingShadow(*this, USD)) {
    NamedDecl *Target = USD->getUnderlyingDecl();
    if (auto *TD = dyn_cast<TypeDecl>(Target))
      return BuildCXXReflectExpr(OperatorLoc, OperandLoc,
                                 Context.getTypeDeclType(TD));
    if (auto *Template = dyn_cast<TemplateDecl>(Target))
      return BuildCXXReflectExpr(OperatorLoc, OperandLoc,
                                 TemplateName(Template));
    D = Target;
  }

  D = D->getCanonicalDecl();

  ReflectionKind RK = ReflectionKind::Declaration;
  if (isa<TranslationUnitDecl, NamespaceDecl, NamespaceAliasDecl>(D))
    RK = ReflectionKind::Namespace;
  else if (isa<UsingShadowDecl>(D)) {
    if (!getLangOpts().EntityProxyReflection) {
      Diag(OperandLoc, diag::err_reflect_using_declarator);
      return ExprError();
    }
    RK = ReflectionKind::EntityProxy;
  }

  APValue RV(RK, D);
  return CXXReflectExpr::Create(Context, OperatorLoc,
                                SourceRange(OperandLoc, OperandLoc), RV);
}

// TODO(P2996): Capture whole SourceRange of declaration naming.
ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     SourceLocation OperandLoc,
                                     const TemplateName Template) {
  if (Template.getKind() == TemplateName::OverloadedTemplate) {
    OverloadedTemplateStorage *OTS = Template.getAsOverloadedTemplate();
    SmallVector<NamedDecl *, 8> Candidates(OTS->begin(), OTS->end());
    if (Expr *E = BuildOverloadSetReflection(
            *this, OperatorLoc, SourceRange(OperandLoc, OperandLoc),
            Candidates))
      return E;
    Diag(OperandLoc, diag::err_reflect_overload_set);
    return ExprError();
  }

  APValue RV(ReflectionKind::Template, Template.getAsVoidPointer());
  return CXXReflectExpr::Create(Context, OperatorLoc,
                                SourceRange(OperandLoc, OperandLoc), RV);
}

ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc, Expr *E) {
  // Don't try to evaluate now if it's a value-dependent subexpression.
  if (E->isValueDependent()) {
    if (auto *DRE = dyn_cast<DeclRefExpr>(E);
        DRE && isa<NonTypeTemplateParmDecl>(DRE->getDecl())) {
      Diag(E->getExprLoc(), diag::err_reflect_nttp) << E->getSourceRange();
      return ExprError();
    }
    return CXXReflectExpr::Create(Context, OperatorLoc, E);
  }

  // Check if this is a reference to a declared entity.
  if (auto *DRE = dyn_cast<DeclRefExpr>(E)) {
    Decl *D = DRE->getDecl();
    if (auto *USD = dyn_cast<UsingShadowDecl>(DRE->getFoundDecl());
        USD && !isTransparentUsingShadow(*this, USD))
      D = USD;

    return BuildCXXReflectExpr(OperatorLoc, DRE->getExprLoc(), D);
  }

  // Special case for '^[:splice:]'.
  if (auto *SE = dyn_cast<CXXSpliceExpr>(E))
    return BuildCXXReflectExpr(OperatorLoc, SE);

  // Handles cases like '^fn<int>'.
  if (auto *ULE = dyn_cast<UnresolvedLookupExpr>(E))
    return BuildCXXReflectExpr(OperatorLoc, ULE);

  // An overloaded member named inside a member function ('^^f' for an
  // implicit 'this->f'): its overload set.
  if (auto *UME = dyn_cast<UnresolvedMemberExpr>(E);
      UME && !UME->hasExplicitTemplateArgs()) {
    SmallVector<NamedDecl *, 8> Candidates(UME->decls_begin(),
                                           UME->decls_end());
    if (Expr *R = BuildOverloadSetReflection(
            *this, OperatorLoc, UME->getMemberNameInfo().getSourceRange(),
            Candidates))
      return R;
  }

  // All other expressions are disallowed.
  Diag(E->getExprLoc(), diag::err_reflect_general_expression)
      << E->getSourceRange();
  return ExprError();
}

ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     UnresolvedLookupExpr *E) {
  // If the UnresolvedLookupExpr could refer to multiple candidates, there
  // will be no means of choosing between them. Raise an error indicating
  // lack of support for reflection of overload sets at this time.
  auto *ULE = cast<UnresolvedLookupExpr>(E);

  // A name denoting several functions or function templates reflects its
  // overload set, as lookup found it here (P2996 ext). With explicit template
  // arguments, it must still resolve to a single specialization.
  if (!ULE->hasExplicitTemplateArgs() && ULE->getNumDecls() > 1) {
    SmallVector<NamedDecl *, 8> Candidates(ULE->decls_begin(),
                                           ULE->decls_end());
    if (Expr *R = BuildOverloadSetReflection(
            *this, OperatorLoc, ULE->getNameInfo().getSourceRange(),
            Candidates))
      return R;
  }

  // On the other hand, a unique candidate Decl might refer to a specialized
  // function template. Begin by inventing a 'VarDecl' for a 'const auto'
  // variable which would be initialized by the operand 'ULE'.
  QualType ConstAutoTy = Context.getAutoDeductType().withConst();
  TypeSourceInfo *TSI = Context.CreateTypeSourceInfo(ConstAutoTy, 0);
  auto *InventedVD = VarDecl::Create(Context, nullptr, SourceLocation(),
                                     E->getExprLoc(), nullptr, ConstAutoTy,
                                     TSI, SC_Auto);

  // Use the 'auto' deduction machinery to infer the operand type.
  if (DeduceVariableDeclarationType(InventedVD, true, ULE)) {
    Diag(E->getExprLoc(), diag::err_reflect_overload_set)
        << E->getSourceRange();
    return ExprError();
  }

  // Now use the type to obtain the unique overload candidate that this can
  // refer to; raise an error in the presence of any ambiguity.
  bool HadMultipleCandidates;
  DeclAccessPair FoundOverload;
  FunctionDecl *FoundDecl =
      ResolveAddressOfOverloadedFunction(ULE, InventedVD->getType(), true,
                                         FoundOverload,
                                         &HadMultipleCandidates);
  if (!FoundDecl) {
    Diag(E->getExprLoc(), diag::err_reflect_overload_set);
    return ExprError();
  }
  ExprResult ER = FixOverloadedFunctionReference(E, FoundOverload, FoundDecl);
  assert(!ER.isInvalid() && "could not fix overloaded function reference");

  return BuildCXXReflectExpr(OperatorLoc, ER.get());
}

ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     SubstNonTypeTemplateParmExpr *E) {
  // Evaluate the replacement expression.
  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;

  if (!E->EvaluateAsConstantExpr(ER, Context)) {
    Diag(E->getExprLoc(), diag::err_splice_operand_not_constexpr);
    for (PartialDiagnosticAt PD : Diags)
      Diag(PD.first, PD.second);
    return ExprError();
  }

  // "Promote" function references to the function declarations.
  // There is no analogous distinction between "objects" and "variables" for
  // functions.
  if (E->isLValue() && E->getType()->isFunctionType()) {
    const ValueDecl *VD = ER.Val.getLValueBase().get<const ValueDecl *>();
    return BuildCXXReflectExpr(OperatorLoc, E->getExprLoc(),
                               const_cast<ValueDecl *>(VD));
  }

  APValue RV = ER.Val.Lift(E->getType());
  return CXXReflectExpr::Create(Context, OperatorLoc, E->getSourceRange(), RV);
}

ExprResult Sema::BuildCXXReflectExpr(SourceLocation OperatorLoc,
                                     CXXSpliceExpr *E) {
  assert(!E->isValueDependent());

  Expr *ToEval = E->getModel();
  if (auto *ULE = dyn_cast<UnresolvedLookupExpr>(ToEval)) {
    ExprResult Result = BuildCXXReflectExpr(OperatorLoc, ULE);
    if (Result.isInvalid())
      return ExprError();

    ToEval = Result.get();
  }

  // Evaluate the replacement expression.
  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;

  if (!ToEval->EvaluateAsConstantExpr(ER, Context)) {
    Diag(E->getExprLoc(), diag::err_splice_operand_not_constexpr);
    for (PartialDiagnosticAt PD : Diags)
      Diag(PD.first, PD.second);
    return ExprError();
  }

  return CXXReflectExpr::Create(Context, OperatorLoc, E->getSourceRange(),
                                ER.Val);
}

ExprResult Sema::BuildCXXMetafunctionExpr(
      SourceLocation KwLoc, SourceLocation LParenLoc, SourceLocation RParenLoc,
      unsigned MetaFnID, const CXXMetafunctionExpr::ImplFn &Impl,
      SmallVectorImpl<Expr *> &Args) {
  // Look up the corresponding Metafunction object.
  const Metafunction *MetaFn;
  if (Metafunction::Lookup(MetaFnID, MetaFn)) {
    Diag(Args[0]->getExprLoc(), diag::err_unknown_metafunction);
    return ExprError();
  }

  // Derive the result type from the ResultKind of the metafunction.
  auto DeriveResultTy = [&](QualType &Result) -> bool {
    switch (MetaFn->getResultKind()) {
    case Metafunction::MFRK_bool:
      Result = Context.BoolTy;
      return false;
    case Metafunction::MFRK_metaInfo:
      Result = Context.MetaInfoTy;
      return false;
    case Metafunction::MFRK_tokenSequence:
      Result = Context.TokenSequenceTy;
      return false;
    case Metafunction::MFRK_token:
      Result = Context.MetaTokenTy;
      return false;
    case Metafunction::MFRK_tokenPtr:
      Result = Context.getPointerType(Context.MetaTokenTy.withConst());
      return false;
    case Metafunction::MFRK_sizeT:
      Result = Context.getSizeType();
      return false;
    case Metafunction::MFRK_charPtr:
      Result = Context.getPointerType(Context.CharTy.withConst());
      return false;
    case Metafunction::MFRK_sourceLoc: {
      RecordDecl *SourceLocDecl = lookupStdSourceLocationImpl(KwLoc);
      if (SourceLocDecl)
        Result = Context.getPointerType(
                              Context.getCanonicalTagType(SourceLocDecl).withConst());
      return SourceLocDecl == nullptr;
    }
    case Metafunction::MFRK_spliceFromArg: {
      Expr *TyRefl = Args[1];
      if (TyRefl->isTypeDependent() || TyRefl->isValueDependent()) {
        Result = Context.DependentTy;
        return false;
      }

      SmallVector<PartialDiagnosticAt, 4> Diags;
      Expr::EvalResult ER;
      ER.Diag = &Diags;

      if (!TyRefl->EvaluateAsRValue(ER, Context, true)) {
        Diag(TyRefl->getExprLoc(), diag::err_splice_operand_not_constexpr);
        for (PartialDiagnosticAt PD : Diags)
          Diag(PD.first, PD.second);
        return true;
      }

      if (!ER.Val.isReflection()) {
        Diag(TyRefl->getExprLoc(), diag::err_splice_operand_not_reflection);
        return true;
      }

      if (!ER.Val.isReflectedType()) {
        Diag(TyRefl->getExprLoc(), diag::err_unexpected_reflection_kind) << 0;
        return true;
      }

      Result = ER.Val.getReflectedType().getCanonicalType();
      return false;
    }
    }
    llvm_unreachable("unknown metafunction result kind");
  };
  QualType ResultTy;
  if (DeriveResultTy(ResultTy))
    return ExprError();
  // Metafunctions take and give the compiler's token arrays; a program has
  // std::meta::token_sequence.
  for (Expr *&Arg : Args)
    if (!Arg->isTypeDependent() && Arg->getType()->isStdMetaTokenSequenceType())
      Arg = UnwrapTokenSequence(*this, Arg);
  Expr *Call = CXXMetafunctionExpr::Create(Context, MetaFnID, Impl, ResultTy,
                                           Args, KwLoc, LParenLoc, RParenLoc);
  if (ResultTy->isTokenSequenceType() &&
      !getStdMetaTokenSequenceType().isNull())
    return BuildTokenSequenceValue(Call);
  return Call;
}

ExprResult Sema::BuildExplDependentCallExpr(Expr *SubExpr,
                                            unsigned TemplateDepth) {
  return ExplDependentCallExpr::Create(Context, SubExpr, TemplateDepth);
}

namespace clang {
void initASTContextMetaActions(Sema &S, ASTContext &Ctx) {
  Ctx.setMetaActions(new (Ctx) MetaActionsImpl(S));
}
} // namespace clang

SpliceResult
Sema::BuildSpliceSpecifier(SourceLocation LSpliceLoc, Expr *Operand,
                           SourceLocation RSpliceLoc,
                           const ASTTemplateArgumentListInfo *TArgs) {
  ExprResult Result = DefaultLvalueConversion(Operand);
  if (Result.isInvalid())
    return SpliceError();
  Operand = Result.get();

  // The splice operand is always constant-evaluated, so remove any
  // consteval-only tracking that was added by DefaultLvalueConversion.
  ExprEvalContexts.back().ConstevalOnly.erase(Operand);

  auto Dep = toSpliceSpecifierDependence(Operand->getDependence());
  if (Dep == SpliceSpecifierDependence::None &&
      Operand->getType() != Context.MetaInfoTy) {
    Result = PerformImplicitConversion(Operand, Context.MetaInfoTy,
                                       AssignmentAction::Converting, false);
    if (Result.isInvalid())
      return SpliceError();
    Operand = Result.get();
  }
  return SpliceSpecifier::Create(Context, LSpliceLoc, Operand, RSpliceLoc,
                                 TArgs);
}

QualType Sema::BuildReflectionSpliceType(SourceLocation TypenameKWLoc,
                                         SpliceSpecifier *Splice,
                                         bool Complain) {
  // Only a dependent operand makes the designated entity unknowable. A
  // constant operand with dependent template arguments (e.g.,
  // 'typename [:R:]<Ts...>') still names a specific template, so resolve it
  // now and let CheckTemplateIdType produce an ordinary dependent
  // template-specialization type, which deduction and mangling understand.
  if (toSpliceSpecifierDependence(Splice->getOperand()->getDependence()) !=
      SpliceSpecifierDependence::None) {
    return Context.getReflectionSpliceType(TypenameKWLoc, Splice,
                                           Context.DependentTy);
  }

  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;

  if (!Splice->getOperand()->EvaluateAsRValue(ER, Context, true)) {
    Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_constexpr);
    for (PartialDiagnosticAt PD : Diags)
      Diag(PD.first, PD.second);
    return QualType();
  }

  if (!ER.Val.isReflection()) {
    Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_reflection);
    return QualType();
  }
  APValue Refl = MaybeUnproxy(Context, ER.Val);

  QualType ReflectedTy;
  if (Refl.isReflectedTemplate() &&
      !isa<ConceptDecl>(Refl.getReflectedTemplate().getAsTemplateDecl())) {
    if (Splice->isSpecialization()) {
      TemplateArgumentListInfo TAListInfo;
      for (const auto &TArg : Splice->getTemplateArgs()->arguments())
        TAListInfo.addArgument(TArg);
      ReflectedTy =
          CheckTemplateIdType(ElaboratedTypeKeyword::None,
                              Refl.getReflectedTemplate(),
                              Splice->getBeginLoc(), TAListInfo,
                              /*Scope=*/nullptr,
                              /*ForNestedNameSpecifier=*/false);
      if (ReflectedTy.isNull()) {
        return QualType();
      }
    } else {
      ReflectedTy =
          Context.getDeducedTemplateSpecializationType(
              DeducedKind::Undeduced, QualType(), ElaboratedTypeKeyword::None,
              Refl.getReflectedTemplate());
    }
  } else if (!Refl.isReflectedType()) {
    if (Complain)
      Diag(Splice->getBeginLoc(),
           diag::err_unexpected_reflection_kind_in_splice) << 0;
    return QualType();
  } else {
    ReflectedTy = Refl.getReflectedType();
  }

  // Check if the type refers to a substituted but uninstantiated template.
  if (auto *TT = dyn_cast<TagType>(ReflectedTy)) {
    if (auto *CTD = dyn_cast<ClassTemplateSpecializationDecl>(TT->getDecl());
        CTD && CTD->getSpecializationKind() == TSK_Undeclared) {
      TemplateName TName(CTD->getSpecializedTemplate());

      const TemplateArgumentList &TAList =
              CTD->getTemplateInstantiationArgs();
      TemplateArgumentListInfo TAListInfo(
              addLocToTemplateArgs(*this, TAList.asArray(),
                                   Splice->getBeginLoc()));

      ReflectedTy = CheckTemplateIdType(
          ElaboratedTypeKeyword::None, TName, Splice->getBeginLoc(), TAListInfo,
          /*Scope=*/nullptr, /*ForNestedNameSpecifier=*/false);
      if (ReflectedTy.isNull())
        return QualType();
    }
  }

  return Context.getReflectionSpliceType(TypenameKWLoc, Splice, ReflectedTy);
}

QualType Sema::BuildReflectionSpliceTypeLoc(TypeLocBuilder &TLB,
                                            SourceLocation TypenameKWLoc,
                                            SpliceSpecifier *Splice,
                                            bool Complain) {
  QualType SpliceTy = BuildReflectionSpliceType(TypenameKWLoc, Splice,
                                                Complain);
  if (SpliceTy.isNull())
    return QualType();
  SourceLocation Loc =
      cast<ReflectionSpliceType>(SpliceTy)->getSplice()->getBeginLoc();

  if (isa<TemplateSpecializationType>(SpliceTy)) {
    auto TL = TLB.push<TemplateSpecializationTypeLoc>(SpliceTy);
    TL.initializeLocal(Context, Loc);
    return SpliceTy;
  } else if (isa<DeducedTemplateSpecializationType>(SpliceTy)) {
    auto TL = TLB.push<DeducedTemplateSpecializationTypeLoc>(SpliceTy);
    TL.setTemplateNameLoc(Loc);
    return SpliceTy;
  }

  TLB.push<ReflectionSpliceTypeLoc>(SpliceTy);

  return SpliceTy;
}

static ValueDecl *normalizeSplicedMemberDecl(ValueDecl *VD) {
  auto *FD = dyn_cast_or_null<FieldDecl>(VD);
  if (!FD)
    return VD;

  auto *InnerRD = dyn_cast<RecordDecl>(FD->getDeclContext());
  if (!InnerRD || !InnerRD->isAnonymousStructOrUnion())
    return VD;

  // Walk up through anonymous records; the injected decl we want lives in the
  // first non-anonymous containing record.
  DeclContext *DC = InnerRD->getDeclContext();
  auto *OuterRD = dyn_cast<CXXRecordDecl>(DC);
  while (OuterRD && OuterRD->isAnonymousStructOrUnion()) {
    DC = OuterRD->getDeclContext();
    OuterRD = dyn_cast<CXXRecordDecl>(DC);
  }
  if (!OuterRD)
    return VD;

  if (IndirectFieldDecl *IFD = Sema::findInjectedIndirectField(OuterRD, FD))
    return IFD;

  return VD;
}

ExprResult Sema::BuildReflectionSpliceExpr(SourceLocation TemplateKWLoc,
                                           SpliceSpecifier *Splice,
                                           bool AllowMemberReference) {
  if (Splice->getDependence() == SpliceSpecifierDependence::None) {
    SmallVector<PartialDiagnosticAt, 4> Diags;
    Expr::EvalResult ER;
    ER.Diag = &Diags;

    if (!Splice->getOperand()->EvaluateAsConstantExpr(ER, Context)) {
      Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_constexpr);
      for (PartialDiagnosticAt PD : Diags)
        Diag(PD.first, PD.second);
      return ExprError();
    }

    if (!ER.Val.isReflection()) {
      Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_reflection);
      return ExprError();
    }
    APValue Refl = MaybeUnproxy(Context, ER.Val);

    bool RequireTemplate = TemplateKWLoc.isValid() ||
                           Splice->isSpecialization();
    if (RequireTemplate && !Refl.isReflectedTemplate() &&
        !Refl.isReflectedOverloadSet()) {
      Diag(Splice->getBeginLoc(),
           diag::err_unexpected_reflection_kind_in_splice) << 3;
      return ExprError();
    }

    Expr *Result = nullptr;
    switch (Refl.getReflectionKind()) {
    case ReflectionKind::Declaration: {
      Decl *TheDecl = Refl.getReflectedDecl();

      // Class members may not be implicitly referenced through a splice.
      if (!AllowMemberReference &&
          (isa<FieldDecl>(TheDecl) ||
           (isa<CXXMethodDecl>(TheDecl) &&
            dyn_cast<CXXMethodDecl>(TheDecl)->isInstance()))) {
        Diag(Splice->getBeginLoc(),
             diag::err_dependent_splice_implicit_member_reference)
          << Splice->getSourceRange();
        Diag(Splice->getBeginLoc(),
             diag::note_dependent_splice_explicit_this_may_fix)
          << Splice->getSourceRange();
        return ExprError();
      }

      if (auto *FD = dyn_cast<FieldDecl>(TheDecl);
          FD && FD->isUnnamedBitField()) {
        Diag(Splice->getBeginLoc(), diag::err_splice_unnamed_bit_field);
        return ExprError();
      }

      if (auto *VD = dyn_cast<VarDecl>(TheDecl);
          VD && CheckSpliceVar(*this, VD, Splice->getSourceRange()))
        return ExprError();
      auto * VD = normalizeSplicedMemberDecl(cast<ValueDecl>(TheDecl));

      // Create a new DeclRefExpr, since the operand of the reflect expression
      // was parsed in an unevaluated context (but a splice expression is not
      // necessarily, and frequently not, in such a context).
      Result = CreateRefToDecl(*this, VD, Splice->getBeginLoc());
      MarkDeclRefReferenced(cast<DeclRefExpr>(Result), nullptr);
      Result = CXXSpliceExpr::Create(Context, Result->getValueKind(),
                                     TemplateKWLoc, Splice, Result,
                                     AllowMemberReference);
      break;
    }
    case ReflectionKind::Object: {
      QualType QT = Refl.getTypeOfReflectedResult(Context);
      Expr *OVE = new (Context) OpaqueValueExpr(Splice->getBeginLoc(), QT,
                                                VK_LValue);
      Expr *CE = ConstantExpr::Create(Context, OVE,
                                      Refl.getReflectedObject());

      Result = CXXSpliceExpr::Create(Context, VK_LValue, TemplateKWLoc,
                                     Splice, CE, AllowMemberReference);
      break;
    }
    case ReflectionKind::Value: {
      QualType QT = Refl.getTypeOfReflectedResult(Context);
      Expr *OVE = new (Context) OpaqueValueExpr(Splice->getBeginLoc(), QT,
                                                VK_PRValue);
      Expr *CE = ConstantExpr::Create(Context, OVE, Refl.getReflectedValue());

      Result = CXXSpliceExpr::Create(Context, VK_PRValue, TemplateKWLoc,
                                     Splice, CE, AllowMemberReference);
      break;
    }
    case ReflectionKind::Template: {
      if (TemplateKWLoc.isInvalid()) {
        Diag(Splice->getBeginLoc(),
             diag::err_unexpected_reflection_kind_in_splice)
          << 1 << Splice->getSourceRange();
        return ExprError();
      }

      TemplateName TName = Refl.getReflectedTemplate();
      assert(!TName.isDependent());

      TemplateDecl *TDecl = TName.getAsTemplateDecl();
      DeclarationNameInfo DeclNameInfo(TDecl->getDeclName(),
                                       Splice->getBeginLoc());

      CXXScopeSpec ScopeSpec;
      if (auto *RD = dyn_cast<CXXRecordDecl>(TDecl->getDeclContext())) {
        TypeSourceInfo *TSI = Context.getTrivialTypeSourceInfo(
                RD->getASTContext().getCanonicalTagType(RD), Splice->getBeginLoc());
        ScopeSpec.Make(Context, TSI->getTypeLoc(), Splice->getBeginLoc());
      }

      // TODO(P2996): Would be nice not to have to copy these here.
      TemplateArgumentListInfo TAListInfo;
      if (Splice->isSpecialization()) {
        TAListInfo.setLAngleLoc(Splice->getLAngleLoc());
        TAListInfo.setRAngleLoc(Splice->getRAngleLoc());
        for (const auto &Arg : Splice->getTemplateArgs()->arguments())
          TAListInfo.addArgument(Arg);
      }

      if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TDecl);
          FTD && Splice->isSpecialization()) {
        CheckTemplateArgumentInfo Ignored;
        DefaultArguments DefaultArgs;

        bool ConstraintFailure = false;
        if (CheckTemplateArgumentList(FTD, TemplateKWLoc, TAListInfo,
                                      DefaultArgs, true, Ignored, false,
                                      &ConstraintFailure) ||
            ConstraintFailure)
          return ExprError();
      } else if (auto *VTD = dyn_cast<VarTemplateDecl>(TDecl)) {
        ExprResult ER = CheckVarTemplateId(ScopeSpec, DeclNameInfo, VTD, VTD,
                                           Splice->getBeginLoc(), &TAListInfo);
        if (ER.isInvalid())
          return ExprError();
        Result = ER.get();
        Result = CXXSpliceExpr::Create(Context, VK_LValue, TemplateKWLoc,
                                       Splice, Result, AllowMemberReference);
        break;
      } else if (auto *CD = dyn_cast<ConceptDecl>(TDecl)) {
        ExprResult ER = CheckConceptTemplateId(ScopeSpec, SourceLocation(),
                                               DeclNameInfo, CD, CD,
                                               &TAListInfo);
        if (ER.isInvalid())
          return ExprError();
        Result = ER.get();
        Result = CXXSpliceExpr::Create(Context, VK_PRValue, TemplateKWLoc,
                                       Splice, Result, AllowMemberReference);
        break;
      } else if (isa<ClassTemplateDecl>(TDecl) ||
                 isa<TypeAliasTemplateDecl>(TDecl)) {
        Diag(Splice->getBeginLoc(),
             diag::err_unexpected_reflection_template_kind) << 1;
        return ExprError();
      }

      UnresolvedSet<1> DeclSet;
      DeclSet.addDecl(TDecl);
      Result = UnresolvedLookupExpr::Create(
          Context, nullptr, ScopeSpec.getWithLocInContext(Context),
          SourceLocation(), DeclNameInfo, false, &TAListInfo, DeclSet.begin(),
          DeclSet.end(), false, false);

      Result = CXXSpliceExpr::Create(Context, VK_LValue, TemplateKWLoc,
                                     Splice, Result, AllowMemberReference);
      break;
    }
    case ReflectionKind::OverloadSet: {
      // Overload resolution among exactly the set's candidates: no
      // argument-dependent lookup, and (as for any splice) no access check.
      ArrayRef<NamedDecl *> Candidates =
          Refl.getReflectedOverloadSet()->decls();
      auto IsInstanceMember = [](NamedDecl *D) {
        auto *MD = dyn_cast<CXXMethodDecl>(D->getAsFunction());
        return MD && MD->isInstance();
      };
      if (!AllowMemberReference && llvm::all_of(Candidates, IsInstanceMember)) {
        Diag(Splice->getBeginLoc(),
             diag::err_dependent_splice_implicit_member_reference)
            << Splice->getSourceRange();
        Diag(Splice->getBeginLoc(),
             diag::note_dependent_splice_explicit_this_may_fix)
            << Splice->getSourceRange();
        return ExprError();
      }

      // Members of one class are named as that class's.
      CXXScopeSpec ScopeSpec;
      DeclContext *DC = Candidates.front()->getDeclContext();
      if (auto *RD = dyn_cast<CXXRecordDecl>(DC);
          RD && llvm::all_of(Candidates, [&](NamedDecl *D) {
            return D->getDeclContext() == DC;
          })) {
        TypeSourceInfo *TSI = Context.getTrivialTypeSourceInfo(
            Context.getCanonicalTagType(RD), Splice->getBeginLoc());
        ScopeSpec.Make(Context, TSI->getTypeLoc(), Splice->getBeginLoc());
      }

      TemplateArgumentListInfo TAListInfo;
      if (Splice->isSpecialization()) {
        TAListInfo.setLAngleLoc(Splice->getLAngleLoc());
        TAListInfo.setRAngleLoc(Splice->getRAngleLoc());
        for (const auto &Arg : Splice->getTemplateArgs()->arguments())
          TAListInfo.addArgument(Arg);
      }

      // The most recent declarations, which have every default argument.
      // With template arguments, only the function templates are candidates
      // (as only templates are found for a name followed by '<').
      UnresolvedSet<8> DeclSet;
      for (NamedDecl *D : Candidates)
        if (!Splice->isSpecialization() || isa<FunctionTemplateDecl>(D))
          DeclSet.addDecl(cast<NamedDecl>(D->getMostRecentDecl()), AS_public);
      if (DeclSet.empty()) {
        Diag(Splice->getBeginLoc(),
             diag::err_unexpected_reflection_kind_in_splice)
            << 3 << Splice->getSourceRange();
        return ExprError();
      }
      DeclarationNameInfo NameInfo(Candidates.front()->getDeclName(),
                                   Splice->getBeginLoc());
      Result = UnresolvedLookupExpr::Create(
          Context, /*NamingClass=*/nullptr,
          ScopeSpec.getWithLocInContext(Context), SourceLocation(), NameInfo,
          /*RequiresADL=*/false,
          Splice->isSpecialization() ? &TAListInfo : nullptr, DeclSet.begin(),
          DeclSet.end(), false, false);
      Result = CXXSpliceExpr::Create(Context, VK_LValue, TemplateKWLoc, Splice,
                                     Result, AllowMemberReference);
      break;
    }
    case ReflectionKind::BaseSpecifier:
      if (AllowMemberReference) {
        // Base specifier splices are only valid as member references.
        // Create a CXXSpliceExpr that holds the evaluated reflection value
        // so BuildMemberReferenceExpr can handle it.
        Expr *OVE = new (Context) OpaqueValueExpr(Splice->getBeginLoc(),
                                                  Context.MetaInfoTy,
                                                  VK_PRValue);
        Expr *CE = ConstantExpr::Create(Context, OVE, Refl);
        Result = CXXSpliceExpr::Create(Context, VK_LValue, TemplateKWLoc,
                                       Splice, CE, AllowMemberReference);
        break;
      }
      [[fallthrough]];
    case ReflectionKind::Null:
    case ReflectionKind::Type:
    case ReflectionKind::Namespace:
    case ReflectionKind::Parameter:
    case ReflectionKind::DataMemberSpec:
    case ReflectionKind::DeclarationSpec:
    case ReflectionKind::Annotation:
    case ReflectionKind::Expression:
      Diag(Splice->getBeginLoc(),
           diag::err_unexpected_reflection_kind_in_splice)
          << 1 << Splice->getSourceRange();
      return ExprError();
    case ReflectionKind::EntityProxy:
      llvm_unreachable("proxies should already have been unwrapped");
    }
    return Result;
  }
  return CXXSpliceExpr::Create(Context, VK_PRValue, TemplateKWLoc,
                               Splice, nullptr, AllowMemberReference);
}

DeclResult Sema::BuildReflectionSpliceNamespace(SpliceSpecifier *Splice) {
  if (Splice->getDependence() != SpliceSpecifierDependence::None) {
    return DependentNamespaceDecl::Create(Context, CurContext, Splice);
  }

  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;

  if (!Splice->getOperand()->EvaluateAsRValue(ER, Context, true)) {
    Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_constexpr);
    for (PartialDiagnosticAt PD : Diags)
      Diag(PD.first, PD.second);
    return DeclError();
  }

  if (!ER.Val.isReflection()) {
    Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_reflection);
    return DeclError();
  }

  if (!ER.Val.isReflectedNamespace()) {
    Diag(Splice->getBeginLoc(), diag::err_unexpected_reflection_kind) << 2;
    return DeclError();
  } else if (isa<TranslationUnitDecl>(ER.Val.getReflectedNamespace())) {
    Diag(Splice->getBeginLoc(),
         diag::err_splice_global_scope_as_namespace);
    return DeclError();
  }

  return ER.Val.getReflectedNamespace();
}

// Whether RD's implicitly-declared 'operator template' is defined as deleted:
// RD has a direct base class or non-static data member that is not public, or
// whose type (or array element type) is not structural. (A mutable member
// makes RD non-structural, but doesn't delete its operator template.)
static bool implicitOperatorTemplateIsDeleted(ASTContext &C,
                                              CXXRecordDecl *RD) {
  for (const CXXBaseSpecifier &B : RD->bases())
    if (B.getAccessSpecifier() != AS_public ||
        !C.getBaseElementType(B.getType())->isStructuralType())
      return true;
  for (FieldDecl *F : RD->fields())
    if (F->getAccess() != AS_public ||
        !C.getBaseElementType(F->getType())->isStructuralType())
      return true;
  return false;
}

void Sema::DeclareImplicitOperatorTemplate(CXXRecordDecl *RD) {
  if (!getLangOpts().Reflection || !getLangOpts().CPlusPlus29 || !RD)
    return;
  RD = RD->getDefinition();
  if (!RD || !RD->isCompleteDefinition() || RD->isDependentType() ||
      RD->isAnonymousStructOrUnion() || RD->isInvalidDecl())
    return;

  // A user-declared one (even one whose constraints aren't satisfied, as for
  // vector<T, A> with a custom allocator) suppresses the implicit one, as a
  // user-declared copy constructor does; and so does an earlier implicit one.
  DeclarationName Name =
      Context.DeclarationNames.getCXXOperatorName(OO_Template);
  if (!RD->lookup(Name).empty())
    return;

  //   consteval std::meta::info C::operator template() const
  // an inline public member of its class.
  SourceLocation Loc = RD->getLocation();
  FunctionProtoType::ExtProtoInfo EPI;
  EPI.TypeQuals.addConst();
  QualType FnTy = Context.getFunctionType(Context.MetaInfoTy, {}, EPI);
  auto *MD = CXXMethodDecl::Create(
      Context, RD, Loc, DeclarationNameInfo(Name, Loc), FnTy,
      /*TInfo=*/nullptr, SC_None, getCurFPFeatures().isFPConstrained(),
      /*isInline=*/true, ConstexprSpecKind::Consteval, Loc);
  MD->setAccess(AS_public);
  MD->setImplicit();
  MD->setDefaulted();
  if (implicitOperatorTemplateIsDeleted(Context, RD))
    SetDeclDeleted(MD, Loc);
  RD->addDecl(MD);
}

CXXMethodDecl *Sema::LookupReflectConstantCustomization(CXXRecordDecl *RD) {
  if (!RD || !RD->hasDefinition() || !RD->hasReflectConstant())
    return nullptr;

  // The customization is not inherited, so look only at direct members.
  // A constrained customization with unsatisfied constraints counts as
  // absent (it never set HasReflectConstant, but be defensive here too).
  DeclarationName Name =
      Context.DeclarationNames.getCXXOperatorName(OO_Template);
  for (NamedDecl *ND : RD->lookup(Name))
    if (auto *MD = dyn_cast<CXXMethodDecl>(ND->getUnderlyingDecl()))
      if (MD->getParent() == RD->getDefinition()) {
        if (MD->getTrailingRequiresClause()) {
          ConstraintSatisfaction Satisfaction;
          if (CheckFunctionConstraints(MD, Satisfaction, MD->getLocation()) ||
              !Satisfaction.IsSatisfied)
            continue;
        }
        return MD;
      }
  return nullptr;
}

CXXMethodDecl *Sema::LookupUserProvidedOperatorTemplate(CXXRecordDecl *RD) {
  if (!RD || !RD->hasDefinition() || !RD->hasReflectConstant() ||
      RD->hasDeletedReflectConstant())
    return nullptr;
  CXXMethodDecl *CP = LookupReflectConstantCustomization(RD);
  if (!CP || CP->isDefaulted() || CP->isDeleted())
    return nullptr;
  return CP;
}

bool Sema::HasUserProvidedOperatorTemplateSubobject(QualType T) {
  T = Context.getBaseElementType(T).getCanonicalType().getUnqualifiedType();
  CXXRecordDecl *RD = T->getAsCXXRecordDecl();
  if (!RD || !RD->hasDefinition() || RD->isDependentType())
    return false;
  RD = RD->getDefinition();

  if (auto It = UserProvidedOperatorTemplateSubobjectCache.find(RD);
      It != UserProvidedOperatorTemplateSubobjectCache.end())
    return It->second;

  bool Result =
      LookupUserProvidedOperatorTemplate(RD) ||
      llvm::any_of(RD->bases(),
                   [&](const CXXBaseSpecifier &BS) {
                     return HasUserProvidedOperatorTemplateSubobject(
                         BS.getType());
                   }) ||
      llvm::any_of(RD->fields(), [&](const FieldDecl *FD) {
        return !FD->getType()->isReferenceType() &&
               HasUserProvidedOperatorTemplateSubobject(FD->getType());
      });
  UserProvidedOperatorTemplateSubobjectCache[RD] = Result;
  return Result;
}

ExprResult Sema::BuildOperatorTemplateCall(Expr *Obj, CXXMethodDecl *CP,
                                           SourceLocation Loc) {
  EnterExpressionEvaluationContext ConstantEvaluated(
      *this, ExpressionEvaluationContext::ImmediateFunctionContext);

  DeclarationName Name =
      Context.DeclarationNames.getCXXOperatorName(OO_Template);
  LookupResult LR(*this, DeclarationNameInfo(Name, Loc), LookupMemberName);
  // The customization point may be private: the language invokes it on the
  // class's behalf, so access is not checked.
  LR.addDecl(CP, AS_public);
  LR.resolveKind();
  LR.suppressDiagnostics();

  llvm::SaveAndRestore<bool> Invoking(InvokingOperatorTemplate, true);
  ExprResult Ref = BuildMemberReferenceExpr(
      Obj, Obj->getType(), Loc, /*IsArrow=*/false, CXXScopeSpec(),
      SourceLocation(), nullptr, LR, nullptr, nullptr);
  if (Ref.isInvalid())
    return ExprError();
  return BuildCallExpr(nullptr, Ref.get(), Loc, {}, Loc);
}

bool Sema::EvaluateReflectConstantCustomization(Expr *ArgExpr,
                                                QualType ParamType,
                                                SourceLocation Loc,
                                                APValue &Result) {
  Result = APValue();
  CXXRecordDecl *RD = ParamType->getAsCXXRecordDecl();
  assert(RD && RD->hasReflectConstant() && "not a customized class type");

  if (RD->hasDeletedReflectConstant()) {
    Diag(Loc, diag::err_reflect_constant_deleted)
        << Context.getCanonicalTagType(RD);
    return true;
  }

  CXXMethodDecl *CP = LookupReflectConstantCustomization(RD);
  assert(CP && "customized class type without a customization point");

  // A defaulted customization keeps the value-based template parameter
  // object machinery; the caller handles that case.
  if (CP->isDefaulted())
    return false;

  APValue First;
  if (EvaluateOperatorTemplateCall(ArgExpr, CP, Loc, First))
    return true;
  return CompleteReflectConstantCustomization(RD, First, Loc, Result);
}

bool Sema::EvaluateOperatorTemplateCall(Expr *Obj, CXXMethodDecl *CP,
                                        SourceLocation Loc, APValue &Out) {
  ExprResult Call = BuildOperatorTemplateCall(Obj, CP, Loc);
  if (Call.isInvalid())
    return true;

  // Evaluation failure is a hard error (consteval evaluation failures are
  // not SFINAE-able); the conditions on the returned object are checked by
  // the caller and are substitution failures.
  SmallVector<PartialDiagnosticAt, 4> Notes;
  Expr::EvalResult ER;
  ER.Diag = &Notes;
  if (!Call.get()->EvaluateAsConstantExpr(ER, Context)) {
    Diag(Loc, diag::err_reflection_op_not_constant) << /*generic*/ 0;
    for (PartialDiagnosticAt &Note : Notes)
      Diag(Note.first, Note.second);
    return true;
  }
  Out = MaybeUnproxy(Context, ER.Val);
  return false;
}

bool Sema::CompleteReflectConstantCustomization(CXXRecordDecl *RD,
                                                const APValue &First,
                                                SourceLocation Loc,
                                                APValue &Result) {
  Result = APValue();
  CXXMethodDecl *CP = LookupReflectConstantCustomization(RD);
  assert(CP && !CP->isDefaulted() && "not a user-provided customization");

  QualType ExpectedTy = Context.getCanonicalTagType(RD).withConst();

  // An lvalue expression of type 'const C' designating the object 'Obj'.
  auto DesignateObject = [&](const APValue &Obj) -> Expr * {
    Expr *OVE = new (Context) OpaqueValueExpr(Loc, ExpectedTy, VK_LValue);
    return ConstantExpr::Create(Context, OVE, Obj);
  };

  // Turn the returned reflection into an lvalue designating the object O --
  // the object declared by a variable, or a subobject of such an object --
  // checking the conditions on O (returns true on error, with Select set for
  // err_reflect_constant_bad_result).
  auto ExtractObject = [&](const APValue &Refl, APValue &Obj, unsigned &Select,
                           QualType &FoundTy) -> bool {
    Obj = APValue();
    FoundTy = QualType();
    Select = 0;
    if (!Refl.isReflection())
      return true;

    switch (Refl.getReflectionKind()) {
    case ReflectionKind::Declaration:
      if (auto *VD = dyn_cast<VarDecl>(Refl.getReflectedDecl());
          VD && !VD->getType()->isReferenceType()) {
        Obj = APValue(APValue::LValueBase(VD), CharUnits::Zero(),
                      ArrayRef<APValue::LValuePathEntry>(),
                      /*OnePastTheEnd=*/false);
        FoundTy = VD->getType();
      }
      break;
    case ReflectionKind::Object:
      Obj = Refl.getReflectedObject();
      FoundTy = Refl.getTypeOfReflectedResult(Context);
      break;
    default:
      break;
    }
    // O is a variable's object or one of its subobjects (not, e.g., a
    // temporary, a string literal, or one past the end of an array).
    VarDecl *VD = nullptr;
    if (Obj.isLValue() && Obj.hasLValuePath() && !Obj.isLValueOnePastTheEnd())
      VD = const_cast<VarDecl *>(dyn_cast_or_null<VarDecl>(
          Obj.getLValueBase().dyn_cast<const ValueDecl *>()));
    if (!VD) {
      Obj = APValue();
      return true;
    }
    bool IsSubobject = !Obj.getLValuePath().empty();

    if (!VD->hasGlobalStorage()) {
      Select = 1;
      return true;
    }
    // The returned variable may be a not-yet-instantiated specialization
    // (e.g. a variable template specialization named only inside the
    // customization body); instantiate its definition before judging
    // constant usability.
    if (!VD->isUsableInConstantExpressions(Context) &&
        isa<VarTemplateSpecializationDecl>(VD))
      InstantiateVariableDefinition(Loc, VD, /*Recursive=*/false,
                                    /*DefinitionRequired=*/true);
    if (!VD->isUsableInConstantExpressions(Context)) {
      Select = 2;
      return true;
    }
    if (!VD->hasLinkage()) {
      Select = 3;
      return true;
    }
    // A subobject inherits the variable's constness (usable in constant
    // expressions implies const); compare the types without qualifiers.
    if (!Context.hasSameUnqualifiedType(FoundTy, ExpectedTy) ||
        (!IsSubobject && !FoundTy.isConstQualified())) {
      Select = 4;
      return true;
    }
    // A subobject must itself be usable in constant expressions: not a
    // mutable member, nor an inactive union member.
    if (IsSubobject) {
      Expr::EvalResult ER;
      if (!DesignateObject(Obj)->EvaluateAsRValue(ER, Context,
                                                  /*InConstantContext=*/true)) {
        Select = 2;
        return true;
      }
    }
    return false;
  };

  // Whether the lvalues A and B designate the same object.
  auto SameObject = [](const APValue &A, const APValue &B) {
    auto CanonicalBase = [](const APValue &V) -> const Decl * {
      const auto *D = V.getLValueBase().dyn_cast<const ValueDecl *>();
      return D ? D->getCanonicalDecl() : nullptr;
    };
    return CanonicalBase(A) == CanonicalBase(B) &&
           A.getLValuePath() == B.getLValuePath();
  };

  APValue Obj;
  unsigned Select = 0;
  QualType FoundTy;
  if (ExtractObject(First, Obj, Select, FoundTy)) {
    Diag(Loc, diag::err_reflect_constant_bad_result)
        << Context.getCanonicalTagType(RD) << ExpectedTy << FoundTy << Select;
    return true;
  }

  // Idempotence check: calling the customization on its own result must
  // return a reflection of the same object.
  APValue Second;
  if (EvaluateOperatorTemplateCall(DesignateObject(Obj), CP, Loc, Second))
    return true;

  APValue Obj2;
  if (ExtractObject(Second, Obj2, Select, FoundTy) || !SameObject(Obj, Obj2)) {
    Diag(Loc, diag::err_reflect_constant_not_idempotent)
        << Context.getCanonicalTagType(RD);
    return true;
  }

  Result = std::move(Obj);
  return false;
}

bool Sema::InternStringLiteralValue(APValue &V, bool &Changed,
                                    SourceLocation Loc) {
  Changed = false;
  if (!V.isLValue())
    return false;

  const auto *SL =
      dyn_cast_or_null<StringLiteral>(V.getLValueBase().dyn_cast<const Expr *>());
  if (!SL)
    return false;

  // Only 'char' literals are given an identity. The others can't be let
  // through as they are: a string literal is mangled as just its type, so
  // L"foo" and L"bar" would name the same specialization.
  if (!SL->isOrdinary()) {
    Diag(Loc, diag::err_string_literal_template_arg_not_char) << SL->getType();
    return true;
  }

  // Locate std::meta::__define_static::FixedArray. Interning requires the
  // library machinery to be available.
  auto FindFixedArray = [&]() -> VarTemplateDecl * {
    NamespaceDecl *StdMeta = lookupStdMetaNamespace();
    if (!StdMeta)
      return nullptr;
    DeclarationName DSName(&Context.Idents.get("__define_static"));
    NamespaceDecl *DS = nullptr;
    for (NamedDecl *ND : StdMeta->lookup(DSName))
      DS = dyn_cast<NamespaceDecl>(ND);
    if (!DS)
      return nullptr;
    DeclarationName FAName(&Context.Idents.get("FixedArray"));
    for (NamedDecl *ND : DS->lookup(FAName))
      if (auto *VTD = dyn_cast<VarTemplateDecl>(ND->getUnderlyingDecl()))
        return VTD;
    return nullptr;
  };

  VarTemplateDecl *FixedArray = FindFixedArray();
  if (!FixedArray) {
    Diag(Loc, diag::err_implied_std_meta_member_not_found)
        << "__define_static::FixedArray";
    return true;
  }

  // Build the template arguments <char, C0, C1, ..., '\0'>.
  StringRef Str = SL->getString();
  SmallVector<TemplateArgument, 16> TArgs;
  TArgs.push_back(TemplateArgument(Context.CharTy));
  auto PushChar = [&](char C) {
    llvm::APSInt Val(
        llvm::APInt(Context.getIntWidth(Context.CharTy), C,
                    Context.CharTy->isSignedIntegerType()),
        !Context.CharTy->isSignedIntegerType());
    TArgs.push_back(TemplateArgument(Context, Val, Context.CharTy));
  };
  for (char C : Str)
    PushChar(C);
  PushChar('\0');

  // Intern (or find) the FixedArray<char, ...> specialization.
  void *InsertPos;
  VarDecl *Spec = FixedArray->findSpecialization(TArgs, InsertPos);
  if (!Spec) {
    TemplateArgumentListInfo TAListInfo;
    {
      EnterExpressionEvaluationContext Ctx(
          *this, ExpressionEvaluationContext::ImmediateFunctionContext);
      for (const TemplateArgument &TA : TArgs)
        TAListInfo.addArgument(getTrivialTemplateArgumentLoc(
            TA, TA.getNonTypeTemplateArgumentType(), Loc));
      TAListInfo.setLAngleLoc(Loc);
      TAListInfo.setRAngleLoc(Loc);
    }
    DeclResult Result = CheckVarTemplateId(FixedArray, Loc, Loc, TAListInfo,
                                           /*SetWrittenArgs=*/false);
    if (Result.isInvalid())
      return true;
    Spec = cast<VarTemplateSpecializationDecl>(Result.get());
    if (!Spec->getTemplateSpecializationKind())
      Spec->setTemplateSpecializationKind(TSK_ImplicitInstantiation);
  }
  if (!Spec->isUsableInConstantExpressions(Context))
    InstantiateVariableDefinition(Loc, Spec, /*Recursive=*/false,
                                  /*DefinitionRequired=*/true);

  // Rebase the lvalue onto the interned array, preserving the offset and
  // (array-index) path.
  SmallVector<APValue::LValuePathEntry, 2> Path;
  if (V.hasLValuePath())
    Path.append(V.getLValuePath().begin(), V.getLValuePath().end());
  V = APValue(APValue::LValueBase(Spec), V.getLValueOffset(), Path,
              V.isLValueOnePastTheEnd(), V.isNullPointer());
  Changed = true;
  return false;
}

bool Sema::InternStringLiteralSubobjects(APValue &V, SourceLocation Loc) {
  switch (V.getKind()) {
  case APValue::LValue: {
    bool Changed = false;
    return InternStringLiteralValue(V, Changed, Loc);
  }
  case APValue::Array:
    for (unsigned I = 0, N = V.getArrayInitializedElts(); I != N; ++I)
      if (InternStringLiteralSubobjects(V.getArrayInitializedElt(I), Loc))
        return true;
    return V.hasArrayFiller() &&
           InternStringLiteralSubobjects(V.getArrayFiller(), Loc);
  case APValue::Struct:
    for (unsigned I = 0, N = V.getStructNumBases(); I != N; ++I)
      if (InternStringLiteralSubobjects(V.getStructBase(I), Loc))
        return true;
    for (unsigned I = 0, N = V.getStructNumFields(); I != N; ++I)
      if (InternStringLiteralSubobjects(V.getStructField(I), Loc))
        return true;
    return false;
  case APValue::Union:
    return V.getUnionField() &&
           InternStringLiteralSubobjects(V.getUnionValue(), Loc);
  default:
    return false;
  }
}

bool Sema::EvaluateAsTemplateParameterObject(
    Expr *E, SourceLocation Loc, APValue &Value,
    SmallVectorImpl<PartialDiagnosticAt> &Notes) {
  QualType T = E->getType().getUnqualifiedType();
  assert(T->isRecordType() && E->isPRValue() && "not a class prvalue");

  // Build and evaluate the full-expression
  //   __metafunction(reflect_result, ^^T, E)
  // -- reflect_constant without the copy into its parameter: E's result
  // object is materialized as a temporary that the metafunction normalizes
  // while it's alive, and that is destroyed (with whatever transient
  // allocations it owns) at the end of the full-expression.
  EnterExpressionEvaluationContext ConstantEvaluated(
      *this, ExpressionEvaluationContext::ConstantEvaluated);
  ExprResult Materialized = TemporaryMaterializationConversion(E);
  if (Materialized.isInvalid())
    return true;

  unsigned ID = Metafunction::getReflectResultID();
  llvm::APInt IDVal(Context.getIntWidth(Context.UnsignedIntTy), ID);
  SmallVector<Expr *, 3> Args = {
      IntegerLiteral::Create(Context, IDVal, Context.UnsignedIntTy, Loc),
      CXXReflectExpr::Create(
          Context, Loc, Loc,
          APValue(ReflectionKind::Type,
                  T.getCanonicalType().getAsOpaquePtr())),
      Materialized.get()};
  ExprResult Call = BuildCXXMetafunctionExpr(Loc, Loc, Loc, ID,
                                             getMetafunctionCb(ID), Args);
  if (Call.isInvalid())
    return true;
  Expr *Full = ExprWithCleanups::Create(Context, Call.get(),
                                        /*CleanupsHaveSideEffects=*/true, {});

  Expr::EvalResult ER;
  ER.Diag = &Notes;
  if (!Full->EvaluateAsConstantExpr(ER, Context) || !ER.Val.isReflection())
    return true;
  APValue Refl = MaybeUnproxy(Context, ER.Val);
  if (Refl.getReflectionKind() != ReflectionKind::Object)
    return true;

  // Usually the template parameter object for the normalized value; for a
  // type with a user-provided 'operator template', the object it returned.
  APValue Obj = Refl.getReflectedObject();
  if (const auto *TPOD = dyn_cast_if_present<TemplateParamObjectDecl>(
          Obj.getLValueBase().dyn_cast<const ValueDecl *>());
      TPOD && Obj.hasLValuePath() && Obj.getLValuePath().empty()) {
    Value = TPOD->getValue();
    return false;
  }
  return ReadReflectConstantObject(T->getAsCXXRecordDecl(), Obj, Loc, Value);
}

Expr *Sema::BuildValueHolderRef(QualType T, const APValue &V,
                                SourceLocation Loc) {
  // The customization runs on an object holding V in place -- a template
  // parameter object, which is never destroyed -- rather than on a temporary
  // copy of V. V may already be normalized, its customized subobjects
  // sharing the storage of the objects their customizations returned (e.g.
  // the persisted buffer of a std::string); destroying a copy would free
  // storage it doesn't own.
  QualType ObjTy = T.getCanonicalType().getUnqualifiedType();
  TemplateParamObjectDecl *Holder = Context.getTemplateParamObjectDecl(ObjTy, V);
  Expr *OVE =
      new (Context) OpaqueValueExpr(Loc, ObjTy.withConst(), VK_LValue);
  return ConstantExpr::Create(
      Context, OVE,
      APValue(APValue::LValueBase(Holder), CharUnits::Zero(),
              ArrayRef<APValue::LValuePathEntry>(), /*OnePastTheEnd=*/false));
}

bool Sema::CheckReflectConstantSubobjectCopyable(CXXRecordDecl *RD,
                                                 SourceLocation Loc) {
  // The value must be copyable in constant expressions to be transplanted
  // into an enclosing object.
  CXXConstructorDecl *Copy = LookupCopyingConstructor(RD, Qualifiers::Const);
  if (!Copy || Copy->isDeleted() || !Copy->isConstexpr()) {
    Diag(Loc, diag::err_reflect_constant_subobject_not_copyable)
        << Context.getCanonicalTagType(RD);
    return true;
  }
  return false;
}

bool Sema::ReadReflectConstantObject(CXXRecordDecl *RD, const APValue &Obj,
                                     SourceLocation Loc, APValue &V) {
  QualType ObjTy = Context.getCanonicalTagType(RD).withConst();
  Expr *ObjRef = ConstantExpr::Create(
      Context, new (Context) OpaqueValueExpr(Loc, ObjTy, VK_LValue), Obj);
  Expr::EvalResult ER;
  if (ObjRef->EvaluateAsRValue(ER, Context, /*InConstantContext=*/true)) {
    V = std::move(ER.Val);
    return false;
  }
  Diag(Loc, diag::err_reflect_constant_bad_result)
      << Context.getCanonicalTagType(RD) << ObjTy << QualType() << 2;
  return true;
}

bool Sema::NormalizeReflectConstantValue(QualType T, APValue &V,
                                         SourceLocation Loc) {
  // P4340 is a C++29 extension: below C++29 no customization points are
  // recognized and string literals are not interned, so there is nothing to
  // normalize.
  if (!getLangOpts().CPlusPlus29)
    return false;

  T = Context.getBaseElementType(T);

  // Arrays: normalize every initialized element (the filler too, if any).
  // T is already the element type, so this has to precede any check on T.
  if (V.isArray()) {
    for (unsigned I = 0, N = V.getArrayInitializedElts(); I != N; ++I)
      if (NormalizeReflectConstantValue(T, V.getArrayInitializedElt(I), Loc))
        return true;
    if (V.hasArrayFiller() &&
        NormalizeReflectConstantValue(T, V.getArrayFiller(), Loc))
      return true;
    return false;
  }

  // Pointers and references into string literals: rebase onto the interned
  // FixedArray to get a stable cross-TU identity. What matters is what the
  // value designates, not T: a string literal can also be reached through a
  // 'void const*', a 'char const(*)[N]', or a reference member.
  if (V.isLValue()) {
    bool Changed = false;
    return InternStringLiteralValue(V, Changed, Loc);
  }

  CXXRecordDecl *RD = T->getAsCXXRecordDecl();
  if (!RD || !RD->hasDefinition())
    return false;

  // A customized type: run the value through the customization point and
  // replace it with the returned object's value. This requires building a
  // temporary expression holding V.
  if (RD->hasReflectConstant()) {
    CXXMethodDecl *CP = LookupReflectConstantCustomization(RD);
    if (CP && !CP->isDefaulted() && !CP->isDeleted()) {
      if (CheckReflectConstantSubobjectCopyable(RD, Loc))
        return true;

      APValue Obj;
      if (EvaluateReflectConstantCustomization(BuildValueHolderRef(T, V, Loc),
                                               T.getUnqualifiedType(), Loc,
                                               Obj))
        return true;
      assert(Obj.isLValue() &&
             "non-defaulted customization must produce an object");

      // Replace V with the value of the returned object (which can be a
      // subobject of a variable's object). That object can itself point into
      // string literals, which are now part of the enclosing value.
      return ReadReflectConstantObject(RD, Obj, Loc, V) ||
             InternStringLiteralSubobjects(V, Loc);
    }
    // Defaulted (or deleted, diagnosed elsewhere): fall through to
    // member-wise normalization.
  }

  // Plain structural class (or defaulted customization): recurse into bases
  // and members.
  if (V.isStruct()) {
    unsigned BaseIdx = 0;
    for (const CXXBaseSpecifier &BS : RD->bases()) {
      if (BaseIdx >= V.getStructNumBases())
        break;
      if (NormalizeReflectConstantValue(BS.getType(),
                                        V.getStructBase(BaseIdx), Loc))
        return true;
      ++BaseIdx;
    }
    unsigned FieldIdx = 0;
    for (FieldDecl *FD : RD->fields()) {
      if (FieldIdx >= V.getStructNumFields())
        break;
      // (For a reference member, this only looks at whether it's bound to a
      // string literal; the referent is not itself normalized.)
      if (NormalizeReflectConstantValue(FD->getType(),
                                        V.getStructField(FieldIdx), Loc))
        return true;
      ++FieldIdx;
    }
    return false;
  }

  // Unions: normalize the active member, if any.
  if (V.isUnion()) {
    if (const FieldDecl *FD = V.getUnionField())
      return NormalizeReflectConstantValue(FD->getType(), V.getUnionValue(),
                                           Loc);
    return false;
  }

  return false;
}

// consteval_error_str and consteval_error_at have already reported their
// primary diagnostic. Do not diagnose the enclosing block a second time.
static void diagnoseConstevalBlockFailure(Sema &S, SourceLocation Loc,
                                          ArrayRef<PartialDiagnosticAt> Notes) {
  if (Expr::isConstexprErroneous(Notes))
    return;
  S.Diag(Loc, diag::err_consteval_block_not_constexpr);
  for (const auto &PD : Notes)
    S.Diag(PD.first, PD.second);
}

Decl *Sema::BuildConstevalBlockDeclaration(SourceLocation ConstevalLoc,
                                           Expr *EvaluatingExpr) {
  Decl *Result = ConstevalBlockDecl::Create(Context, CurContext, ConstevalLoc,
                                            EvaluatingExpr);
  CurContext->addDecl(Result);

  // Evaluated per specialization of a class template, a consteval block may
  // inject members the pattern does not have.
  if (EvaluatingExpr->isTypeDependent() || EvaluatingExpr->isValueDependent())
    if (auto *RD = dyn_cast<CXXRecordDecl>(CurContext);
        RD && RD->isDependentContext())
      ClassesWithPendingInjections.insert(RD->getCanonicalDecl());

  if (!EvaluatingExpr->isTypeDependent() &&
      !EvaluatingExpr->isValueDependent()) {
    SmallVector<PartialDiagnosticAt, 4> Diags;
    Expr::EvalResult ER;
    ER.Diag = &Diags;

    ConstantExprKind Kind = ConstantExprKind::PlainlyConstantEvaluated;
    if (!EvaluatingExpr->EvaluateAsConstantExpr(ER, Context, Kind, Result)) {
      diagnoseConstevalBlockFailure(*this, ConstevalLoc, Diags);
    } else {
      // Collect any pending token injections from queue_injection calls.
      PendingInjections.append(ER.PendingInjections.begin(),
                               ER.PendingInjections.end());
    }
  }
  return Result;
}

bool Sema::mayHaveMembersFromInstantiation(const CXXRecordDecl *RD) {
  if (!RD || !RD->isDependentContext())
    return false;
  if (RD->hasDefinition() && RD->hasAnyDependentBases())
    return true;
  return mayHaveInjectedMembers(RD);
}

bool Sema::mayHaveInjectedMembers(const CXXRecordDecl *RD) {
  if (!RD || !RD->isDependentContext())
    return false;
  if (ClassesWithPendingInjections.contains(RD->getCanonicalDecl()))
    return true;
  // An annotation that injects members per specialization: one with an
  // inject_members callback, or one whose type is dependent (so whether it
  // has one is not known).
  const CXXRecordDecl *Def = RD->getDefinition();
  for (const auto *A : (Def ? Def : RD)->specific_attrs<CXX26AnnotationAttr>()) {
    const Expr *Arg = A->getArg();
    if (!Arg || Arg->isTypeDependent())
      return true;
    const auto *AnnotRD = Arg->getType()->getAsCXXRecordDecl();
    if (!AnnotRD || !AnnotRD->hasDefinition())
      continue;
    LookupResult R(*this, &Context.Idents.get("inject_members"),
                   A->getLocation(), LookupMemberName);
    if (LookupQualifiedName(R, const_cast<CXXRecordDecl *>(AnnotRD)))
      return true;
  }
  return false;
}

void Sema::ProcessPendingTokenInjections() {
  if (PendingInjections.empty() || !CanProcessTokenInjections())
    return;
  // Move the injections out so the callback doesn't re-process them.
  SmallVector<Expr::EvalStatus::TokenInjection, 4>
      Injections = std::move(PendingInjections);
  PendingInjections.clear();
  DiagnosticErrorTrap Trap(Diags);
  ProcessTokenInjectionsFromParserBridge(Injections);
  // The parser's diagnostics do not show the instantiation context.
  if (Trap.hasErrorOccurred())
    PrintContextStack();
}

bool Sema::EvaluateInjectMembersAnnotation(Decl *TagDecl, unsigned Index,
                                           TokenSequenceData &Out) {
  Out = TokenSequenceData();

  // inject_members always runs on a non-dependent, being-completed class:
  // at parse time for ordinary classes, and per specialization during
  // instantiation for class templates. It never runs on a dependent pattern
  // -- there the member types are dependent (and the member walk sees
  // nothing), so any decision computed from them would be garbage.
  if (auto *CT = dyn_cast_or_null<ClassTemplateDecl>(TagDecl))
    TagDecl = CT->getTemplatedDecl();
  auto *RD = dyn_cast_or_null<CXXRecordDecl>(TagDecl);
  if (!RD || RD->isDependentType())
    return false;

  // Find the Index'th annotation.
  CXX26AnnotationAttr *A = nullptr;
  unsigned Seen = 0;
  for (auto *Attr : RD->attrs())
    if (auto *AA = dyn_cast<CXX26AnnotationAttr>(Attr))
      if (Seen++ == Index) {
        A = AA;
        break;
      }
  if (!A)
    return false;

  // A dependent annotation cannot be evaluated at definition time.
  if (A->getArg()->isTypeDependent() || A->getArg()->isValueDependent())
    return true;

  QualType AnnotTy = A->getArg()->getType();
  auto *AnnotRD = AnnotTy->getAsCXXRecordDecl();
  if (!AnnotRD)
    return true;

  IdentifierInfo *II = &Context.Idents.get("inject_members");
  SourceLocation Loc = RD->getEndLoc();
  DeclarationNameInfo DNI(II, Loc);
  LookupResult R(*this, DNI, LookupMemberName);
  if (!LookupQualifiedName(R, AnnotRD))
    return true;

  // Build and evaluate: annotation_value.inject_members(^^RD). The class is
  // not yet complete; the returned tokens are parsed as members before it
  // becomes so.
  EnterExpressionEvaluationContext ConstantEvaluated(
      *this, ExpressionEvaluationContext::ImmediateFunctionContext);

  Expr *ObjExpr = const_cast<Expr *>(A->getArg());

  // The reflection of the class's type. For a class template pattern that
  // type is dependent (it is the type the members themselves see), so a
  // ^^-expression for it could not be constant-evaluated; hand the callback
  // a pre-evaluated reflection constant instead.
  QualType ClassTy = Context.getCanonicalTagType(RD);
  APValue ReflVal(ReflectionKind::Type, ClassTy.getAsOpaquePtr());
  Expr *OVE = new (Context)
      OpaqueValueExpr(Loc, Context.MetaInfoTy, VK_PRValue);
  Expr *ReflArg = ConstantExpr::Create(Context, OVE, ReflVal);

  CXXScopeSpec SS;
  ExprResult MemberRef = BuildMemberReferenceExpr(
      ObjExpr, AnnotTy, Loc, /*IsArrow=*/false, SS, SourceLocation(), nullptr,
      R, nullptr, nullptr);
  if (MemberRef.isInvalid())
    return true;

  Expr *Args[] = {ReflArg};
  ExprResult Call = BuildCallExpr(nullptr, MemberRef.get(), Loc, Args, Loc);
  if (Call.isInvalid())
    return true;

  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;
  ConstantExprKind Kind = ConstantExprKind::PlainlyConstantEvaluated;
  // A std::meta::token_sequence result is converted to the compiler's token
  // array (the vector does not outlive the evaluation).
  Expr *ToEvaluate = ConvertToTokenArray(Call.get());
  if (!ToEvaluate->EvaluateAsConstantExpr(ER, Context, Kind, RD)) {
    diagnoseConstevalBlockFailure(*this, Loc, Diags);
    return true;
  }
  if (!ER.Val.isTokenSequence()) {
    Diag(Loc, diag::err_annotation_inject_members_not_tokens) << AnnotTy;
    return true;
  }
  Out = ER.Val.getTokenSequence();
  if (getLangOpts().getDumpMacroExpansions() !=
          LangOptions::MacroExpansionDumpKind::None &&
      !Out.empty())
    DumpTokenExpansion(Loc,
                       "inject_members into '" + RD->getQualifiedNameAsString() +
                           "'",
                       Out);

  // Injections queued by the callback target scopes outside the class; a unary
  // queue_injection targets the nearest enclosing namespace, like on_complete's.
  DeclContext *NS = RD->getDeclContext()->getEnclosingNamespaceContext();
  for (Expr::EvalStatus::TokenInjection Inj : ER.PendingInjections) {
    if (!Inj.TargetDC)
      Inj.TargetDC = NS;
    PendingInjections.push_back(Inj);
  }
  return true;
}

void Sema::HandleAnnotationOnComplete(Decl *TheDecl) {
  // For a class template, the parser hands us the ClassTemplateDecl.
  if (auto *CT = dyn_cast_or_null<ClassTemplateDecl>(TheDecl))
    TheDecl = CT->getTemplatedDecl();
  auto *RD = dyn_cast_or_null<TagDecl>(TheDecl);
  if (!RD)
    return;

  ClassTemplateDecl *CTD = nullptr;
  bool OwnAnnotationsOnly = false;
  if (auto *ED = dyn_cast<EnumDecl>(RD)) {
    // Complete once defined (enumerators and all), or as soon as declared
    // with a fixed underlying type. A dependent enumeration -- a member of a
    // class template, or local to a function template -- runs its callbacks
    // per instantiation. Each declaration runs only the annotations written
    // on it, not those it inherits from an earlier one, so an
    // opaque-enum-declaration followed by the definition runs none twice.
    if (!ED->isComplete() || ED->isDependentContext())
      return;
    OwnAnnotationsOnly = true;
  } else {
    if (!isa<CXXRecordDecl>(RD) || !RD->isCompleteDefinition())
      return;

    // For the pattern of a class template, annotations fire their
    // on_template_defined callback with a reflection of the template itself;
    // on_complete fires for each specialization once it is instantiated.
    // Other dependent definitions (partial specializations, members of class
    // templates) fire neither here: the primary template's callback already
    // covers every specialization.
    if (cast<CXXRecordDecl>(RD)->isDependentType()) {
      CTD = cast<CXXRecordDecl>(RD)->getDescribedClassTemplate();
      if (!CTD || CTD->getDeclContext()->isDependentContext())
        return;
    }
  }

  for (auto *Attr : RD->attrs()) {
    auto *A = dyn_cast<CXX26AnnotationAttr>(Attr);
    if (!A)
      continue;
    if (OwnAnnotationsOnly && A->isInherited())
      continue;

    // A dependent annotation cannot be evaluated at definition time.
    if (CTD &&
        (A->getArg()->isTypeDependent() || A->getArg()->isValueDependent()))
      continue;

    QualType AnnotTy = A->getArg()->getType();
    auto *AnnotRD = AnnotTy->getAsCXXRecordDecl();
    if (!AnnotRD)
      continue;

    // Look up the callback in the annotation's type.
    IdentifierInfo *II =
        &Context.Idents.get(CTD ? "on_template_defined" : "on_complete");
    SourceLocation Loc = RD->getEndLoc();
    DeclarationNameInfo DNI(II, Loc);
    LookupResult R(*this, DNI, LookupMemberName);
    if (!LookupQualifiedName(R, AnnotRD))
      continue;

    // Build: annotation_value.on_complete(^^RD), or
    // annotation_value.on_template_defined(^^CTD) for a pattern.
    // Use ImmediateFunctionContext so that consteval calls and
    // queue_injection inside the callback are treated as plainly
    // constant-evaluated.
    EnterExpressionEvaluationContext ConstantEvaluated(
        *this, ExpressionEvaluationContext::ImmediateFunctionContext);

    // 1. Object expression from the annotation's ConstantExpr.
    Expr *ObjExpr = const_cast<Expr *>(A->getArg());

    // 2. ^^RD or ^^CTD
    ExprResult ReflExpr =
        CTD ? BuildCXXReflectExpr(Loc, Loc, TemplateName(CTD))
            : BuildCXXReflectExpr(Loc, Loc, Context.getCanonicalTagType(RD));
    if (ReflExpr.isInvalid())
      continue;

    // 3. Build member reference: ObjExpr.<callback>
    CXXScopeSpec SS;
    ExprResult MemberRef = BuildMemberReferenceExpr(
        ObjExpr, AnnotTy, Loc, /*IsArrow=*/false,
        SS, SourceLocation(), nullptr, R, nullptr, nullptr);
    if (MemberRef.isInvalid())
      continue;

    // 4. Build call: ObjExpr.<callback>(ReflExpr)
    Expr *Args[] = {ReflExpr.get()};
    ExprResult Call = BuildCallExpr(nullptr, MemberRef.get(),
                                    Loc, Args, Loc);
    if (Call.isInvalid())
      continue;

    // 5. Evaluate as constant expression (like consteval block).
    SmallVector<PartialDiagnosticAt, 4> Diags;
    Expr::EvalResult ER;
    ER.Diag = &Diags;

    ConstantExprKind Kind = ConstantExprKind::PlainlyConstantEvaluated;
    if (!Call.get()->EvaluateAsConstantExpr(ER, Context, Kind, RD)) {
      diagnoseConstevalBlockFailure(*this, Loc, Diags);
      continue;
    }

    // 6. Collect pending token injections. A callback's unary
    // queue_injection goes to the nearest namespace enclosing the type --
    // not to an enclosing class still being defined, a function body, or (in
    // an instantiation) the type itself -- which is where declarations about
    // the type, found by argument-dependent lookup, belong.
    DeclContext *NS = RD->getDeclContext()->getEnclosingNamespaceContext();
    for (Expr::EvalStatus::TokenInjection Inj : ER.PendingInjections) {
      if (!Inj.TargetDC)
        Inj.TargetDC = NS;
      PendingInjections.push_back(Inj);
    }
  }
}

DeclContext *Sema::TryFindDeclContextOf(SpliceSpecifier *Splice) {
  if (Splice->getDependence() != SpliceSpecifierDependence::None)
    return nullptr;

  SmallVector<PartialDiagnosticAt, 4> Diags;
  Expr::EvalResult ER;
  ER.Diag = &Diags;

  if (!Splice->getOperand()->EvaluateAsRValue(ER, Context, true)) {
    Diag(Splice->getBeginLoc(), diag::err_splice_operand_not_constexpr);
    for (PartialDiagnosticAt PD : Diags)
      Diag(PD.first, PD.second);
    return nullptr;
  }
  APValue Refl = MaybeUnproxy(Context, ER.Val);

  switch (Refl.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = Refl.getReflectedType();
    if (auto *RD = QT->getAsTagDecl())
      return RD;

    Diag(Splice->getBeginLoc(), diag::err_expected_class_or_namespace)
        << QT << getLangOpts().CPlusPlus;
    return nullptr;
  }
  case ReflectionKind::Namespace: {
    if (Splice->isSpecialization()) {
      Diag(Splice->getBeginLoc(), diag::err_unexpected_splice_specialization)
          << Splice->getSourceRange();
      return nullptr;
    }

    Decl *NS = Refl.getReflectedNamespace();
    if (auto *A = dyn_cast<NamespaceAliasDecl>(NS))
      NS = A->getNamespace();
    return cast<DeclContext>(NS);
  }
  case ReflectionKind::Template: {
    if (!Splice->isSpecialization()) {
      Diag(Splice->getBeginLoc(),
           diag::err_unexpected_reflection_kind_in_splice)
          << 3 << Splice->getSourceRange();
      return nullptr;
    }

    TemplateArgumentListInfo TAListInfo;
    for (const auto &TArg : Splice->getTemplateArgs()->arguments())
      TAListInfo.addArgument(TArg);
    QualType QT = CheckTemplateIdType(
        ElaboratedTypeKeyword::None, Refl.getReflectedTemplate(),
        SourceLocation(), TAListInfo, /*Scope=*/nullptr,
        /*ForNestedNameSpecifier=*/false);
    if (QT.isNull())
      return nullptr;
    else if (auto *RD = QT->getAsTagDecl())
      return RD;

    Diag(Splice->getBeginLoc(), diag::err_expected_class_or_namespace)
        << QT << getLangOpts().CPlusPlus;
    return nullptr;
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Declaration:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Annotation:
  case ReflectionKind::Expression:
  case ReflectionKind::OverloadSet:
    Diag(Splice->getBeginLoc(), diag::err_expected_class_or_namespace)
        << "spliced entity" << getLangOpts().CPlusPlus;
    return nullptr;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  llvm_unreachable("unknown reflection kind");
}
