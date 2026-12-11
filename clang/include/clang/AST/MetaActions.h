//===--- MetaActions.h - Interface for metafunction actions -----*- C++ -*-===//
//
// Copyright 2024 Bloomberg Finance L.P.
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// \brief Provides an interface for actions requiring semantic analysis from
///        C++26 reflection functions (i.e., metafunctions).
///
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_AST_METAACTIONS_H
#define LLVM_CLANG_AST_METAACTIONS_H

#include <clang/AST/Reflection.h>
#include <clang/AST/TemplateBase.h>
#include <clang/AST/Type.h>
#include <clang/Basic/SourceLocation.h>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/SmallVector.h>

namespace clang {

class AttributeCommonInfo;
class ConceptDecl;
class CXXBasePath;
class CXXRecordDecl;
class Decl;
class DeclContext;
class DeclRefExpr;
class Expr;
class FunctionDecl;
class FunctionTemplateDecl;
class NamedDecl;
struct TagDataMemberSpec;
class TemplateDecl;
class TypeAliasTemplateDecl;
class VarDecl;
class VarTemplateDecl;

// Interface for actions requiring semantic analysis from C++26 reflection
// functions (i.e., metafunctions).
class MetaActions {
public:
  virtual ~MetaActions() {}

                            // ====================
                            // Access-Check Support
                            // ====================

  // Returns the current declaration context.
  virtual Decl *CurrentCtx() const = 0;

  // The next number for std::meta::unique_id, counted per enclosing
  // definition, so that the same code gets the same names wherever it is
  // compiled.
  virtual unsigned NextUniqueNameOrdinal() = 0;

  // Returns whether the declaration 'D' is accessible from 'Ctx'.
  virtual bool IsAccessible(NamedDecl *Target, DeclContext *Ctx,
                            CXXRecordDecl *NamingCls) = 0;

  // Returns whether the base class 'B' is accessible from 'Ctx'.
  virtual bool IsAccessibleBase(QualType BaseTy, QualType DerivedTy,
                                const CXXBasePath &Path,
                                DeclContext *Ctx, SourceLocation AccessLoc) = 0;

                            // ====================
                            // Substitution Support
                            // ====================

  // Returns 'true' if 'TArgs' are allowed template arguments for 'TD'.
  // Otherwise, 'false'.
  virtual bool
  CheckTemplateArgumentList(TemplateDecl *TD,
                            SmallVectorImpl<TemplateArgument> &TArgs,
                            bool SuppressDiagnostics,
                            SourceLocation InstantiateLoc) = 0;

  // Returns the specialization 'TD<TArgs...>'. The template arguments are
  // assumed to be valid for the specialization, as a precondition.
  virtual QualType Substitute(TypeAliasTemplateDecl *TD,
                              ArrayRef<TemplateArgument> TArgs,
                              bool SuppressDiagnostics,
                              SourceLocation InstantiateLoc) = 0;
  virtual FunctionDecl *Substitute(FunctionTemplateDecl *TD,
                                   ArrayRef<TemplateArgument> TArgs,
                                   bool SuppressDiagnostics,
                                   SourceLocation InstantiationLoc) = 0;
  virtual VarDecl *Substitute(VarTemplateDecl *TD,
                              ArrayRef<TemplateArgument> TArgs,
                              bool SuppressDiagnostics,
                              SourceLocation InstantiateLoc) = 0;
  virtual Expr *Substitute(ConceptDecl *TD, ArrayRef<TemplateArgument> TArgs,
                           bool SuppressDiagnostics,
                           SourceLocation InstantiateLoc) = 0;

                          // ========================
                          // Member Iteration Support
                          // ========================

  // If 'D' is a template specialization, then ensures that 'D' is instantiated.
  // Returns 'false' if 'D' could not be instantiated (e.g., failed
  // constraints). Otherwise, 'true'.
  virtual bool EnsureInstantiated(Decl *D, SourceRange Range) = 0;

  // Ensures that any implicit members of 'RD' have been declared.
  virtual void EnsureDeclarationOfImplicitMembers(CXXRecordDecl *RD) = 0;

  // P4340 ext: if 'T' is a class type with a user-provided 'operator
  // template', evaluates it on 'V' and returns, via 'Result', an lvalue
  // designating the returned object -- a variable's object or a subobject of
  // one (checking the conditions on the returned object and idempotence). If
  // 'T' has no user-provided customization point, returns 'false' with
  // 'Result' empty after normalizing the subobjects of 'V' in place. Returns
  // 'true' on (diagnosed) error.
  virtual bool NormalizeReflectConstant(QualType T, APValue &V, APValue &Result,
                                        SourceLocation Loc) = 0;

  // P4340 ext: whether 'T' is, or has a subobject of, a class type with a
  // user-provided 'operator template'. A value of such a type is normalized
  // while the evaluation producing it is live (see below), since the
  // subobject's value may refer to transient allocations.
  virtual bool HasUserProvidedOperatorTemplateSubobject(QualType T) = 0;

  // P4340 ext: for a class type 'T' with a user-provided 'operator template',
  // the call 'Obj.operator template()', for the caller to evaluate. Returns
  // null if 'T' has none, or on (diagnosed) error, setting 'Error'.
  virtual Expr *SynthesizeOperatorTemplateCall(QualType T, Expr *Obj,
                                               SourceLocation Loc,
                                               bool &Error) = 0;

  // P4340 ext: given the reflection 'First' that a call synthesized by
  // SynthesizeOperatorTemplateCall returned, check the conditions on the
  // object it designates and idempotence (and, for a subobject, that 'T' is
  // constexpr copyable). On success, 'Obj' is an lvalue designating the
  // object and 'Value' its value. Returns 'true' on (diagnosed) error.
  virtual bool CompleteOperatorTemplateCall(QualType T, const APValue &First,
                                            bool IsSubobject,
                                            SourceLocation Loc, APValue &Obj,
                                            APValue &Value) = 0;

  // Ensures instantiation of the exception specification of 'FD'.
  virtual void EnsureInstantiationOfExceptionSpec(SourceLocation Loc,
                                                  FunctionDecl *FD) = 0;

  // Returns 'true' if the constraints of 'FD' are satisfied.
  // Otherwise, 'false'.
  virtual bool HasSatisfiedConstraints(FunctionDecl *FD) = 0;

  // If the return type of 'FD' contains an undeduced placeholder and 'FD' is
  // instantiated from a template (e.g., a member of a class template
  // specialization), instantiates its definition to deduce it. Returns 'true'
  // if the return type of 'FD' is (now) deduced. Otherwise, 'false'.
  virtual bool EnsureDeducedReturnType(FunctionDecl *FD,
                                       SourceLocation Loc) = 0;

                             // ==================
                             // Invocation Support
                             // ==================

  // Returns the specialization of 'FD' deduced from the explicit template
  // arguments 'TArgs' and the function arguments 'Args'.
  virtual FunctionDecl *DeduceSpecialization(FunctionTemplateDecl *FTD,
                                             ArrayRef<TemplateArgument> TArgs,
                                             ArrayRef<Expr *> Args,
                                             SourceLocation InstantiateLoc) = 0;

  // Synthesizes a member-access expression for 'Obj.Mem', eliding member
  // lookup.
  virtual Expr *
  SynthesizeDirectMemberAccess(Expr *Obj, CXXReflectExpr *Mem,
                               SourceLocation PlaceholderLoc) = 0;

  // Synthesizes a call expression for 'Fn(Args...)'.
  virtual Expr *SynthesizeCallExpr(Expr *Fn, MutableArrayRef<Expr *> Args) = 0;

  // Speculatively parses 'TSD' as a single expression at the expansion site,
  // with all diagnostics suppressed. Returns the parsed expression if it is
  // valid, and null otherwise (std::meta::test_expression).
  virtual Expr *TestExpression(TokenSequenceData TSD, SourceLocation Loc) = 0;

  // The default argument of \p Param, as the expression an omitted argument
  // is: bound where it was written, instantiated if need be, and used at the
  // invocation of the macro being evaluated (else at \p Loc). Null on error.
  virtual Expr *DefaultArgument(ParmVarDecl *Param, SourceLocation Loc) = 0;

  // The source std::meta::declaration_of clones for a function type \p FnTy
  // (possibly cv- and ref-qualified): an implicit, constexpr, non-static
  // member function of exactly that type, in an implicit class of its own,
  // not visible to lookup. The same one for the same type.
  virtual CXXMethodDecl *FunctionTypePrototype(QualType FnTy,
                                               SourceLocation Loc) = 0;

  virtual NamedDecl *ParseMemberDeclaration(
      TokenSequenceData TSD, TokenSequenceData EnclosingTemplate,
      SourceLocation Loc, size_t &Consumed,
      TemplateParameterList *&EnclosingTPL) = 0;

  virtual ClassTemplateDecl *ParseTemplateHead(TokenSequenceData Head,
                                               SourceLocation Loc) = 0;

  // Qualified name lookup of \p Name in \p DC, as for 'DC::Name'
  // ([namespace.qual], [class.member.lookup]): the declarations found, as
  // found (a using-declaration's shadow, say). False, without diagnostics, if
  // nothing is found or the lookup is ambiguous.
  virtual bool LookupQualified(DeclContext *DC, DeclarationName Name,
                               SourceLocation Loc,
                               SmallVectorImpl<NamedDecl *> &Found) = 0;

  // =======================
  // Class Synthesis Support
  // =======================

  // Returns a new definition of 'D' having the members specified by 'Mems'.
  virtual
  CXXRecordDecl *DefineAggregate(CXXRecordDecl *IncompleteDecl,
                                 ArrayRef<TagDataMemberSpec *> MemberSpecs,
                                 Decl *ContainingDecl,
                                 SourceLocation DefinitionLoc) = 0;

  // Appertains the value represented by 'Value' as an annotation of 'Decl'.
  virtual CXX26AnnotationAttr *Annotate(Decl *TargetDecl, const APValue &Value,
                                        Decl *ContainingDecl,
                                        SourceLocation DefinitionLoc) = 0;

  // Evaluates std::is_convertible_v<From, To> (or is_nothrow_convertible_v).
  virtual bool IsConvertibleType(QualType From, QualType To, bool Nothrow,
                                 SourceLocation Loc) = 0;

                        // ============================
                        // Annotation Synthesis Support
                        // ============================

  virtual AttributeCommonInfo *SynthesizeAnnotation(Expr *CE,
                                                    SourceLocation Loc) = 0;
};
} // namespace clang

#endif
