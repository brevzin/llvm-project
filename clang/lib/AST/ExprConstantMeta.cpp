//===-- ExprConstantMeta.cpp - Functions targeting reflections --*- C++ -*-===//
//
// Copyright 2025 Bloomberg Finance L.P.
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
//  This file implements all metafunctions from the <experimental/meta> header.
//
//===----------------------------------------------------------------------===//

#include "clang/AST/APValue.h"
#include "clang/AST/Attr.h"
#include "clang/AST/CXXInheritance.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclFriend.h"
#include "clang/AST/DeclGroup.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Metafunction.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Reflection.h"
#include "clang/Basic/DiagnosticMetafn.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/Preprocessor.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/raw_ostream.h"


namespace clang {

using EvalFn = Metafunction::EvaluateFn;
using DiagFn = Metafunction::DiagnoseFn;

// -----------------------------------------------------------------------------
// P2996 Metafunction declarations
// -----------------------------------------------------------------------------

static bool get_begin_enumerator_decl_of(APValue &Result, ASTContext &C,
                                         MetaActions &Meta, EvalFn Evaluator,
                                         DiagFn Diagnoser, bool AllowInjection,
                                         QualType ResultTy, SourceRange Range,
                                         ArrayRef<Expr *> Args,
                                         Decl *ContainingDecl);

static bool get_next_enumerator_decl_of(APValue &Result, ASTContext &C,
                                        MetaActions &Meta, EvalFn Evaluator,
                                        DiagFn Diagnoser, bool AllowInjection,
                                        QualType ResultTy, SourceRange Range,
                                        ArrayRef<Expr *> Args,
                                        Decl *ContainingDecl);

static bool get_ith_base_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);

static bool get_ith_template_argument_of(APValue &Result, ASTContext &C,
                                         MetaActions &Meta, EvalFn Evaluator,
                                         DiagFn Diagnoser, bool AllowInjection,
                                         QualType ResultTy, SourceRange Range,
                                         ArrayRef<Expr *> Args,
                                         Decl *ContainingDecl);

static bool get_begin_member_decl_of(APValue &Result, ASTContext &C,
                                     MetaActions &Meta, EvalFn Evaluator,
                                     DiagFn Diagnoser, bool AllowInjection,
                                     QualType ResultTy, SourceRange Range,
                                     ArrayRef<Expr *> Args,
                                     Decl *ContainingDecl);

static bool get_next_member_decl_of(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);

static bool is_structural_type(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool map_decl_to_entity(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool identifier_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool has_identifier(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool operator_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool source_location_of(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool type_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool parent_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool underlying_entity_of(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool proxied_entity_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);

static bool constant_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool object_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool template_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool substitute(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool extract(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_public(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_protected(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);

static bool is_private(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_virtual(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_pure_virtual(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);

static bool is_override(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_deleted(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_defaulted(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);

static bool is_explicit(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_noexcept(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_bit_field(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);

static bool is_enumerator(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool is_final(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool is_const(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_volatile(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_mutable_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);

static bool is_lvalue_reference_qualified(APValue &Result, ASTContext &C,
                                          MetaActions &Meta, EvalFn Evaluator,
                                          DiagFn Diagnoser, bool AllowInjection,
                                          QualType ResultTy, SourceRange Range,
                                          ArrayRef<Expr *> Args,
                                          Decl *ContainingDecl);

static bool is_rvalue_reference_qualified(APValue &Result, ASTContext &C,
                                          MetaActions &Meta, EvalFn Evaluator,
                                          DiagFn Diagnoser, bool AllowInjection,
                                          QualType ResultTy, SourceRange Range,
                                          ArrayRef<Expr *> Args,
                                          Decl *ContainingDecl);

static bool has_static_storage_duration(APValue &Result, ASTContext &C,
                                        MetaActions &Meta, EvalFn Evaluator,
                                        DiagFn Diagnoser, bool AllowInjection,
                                        QualType ResultTy, SourceRange Range,
                                        ArrayRef<Expr *> Args,
                                        Decl *ContainingDecl);

static bool has_thread_storage_duration(APValue &Result, ASTContext &C,
                                        MetaActions &Meta, EvalFn Evaluator,
                                        DiagFn Diagnoser, bool AllowInjection,
                                        QualType ResultTy, SourceRange Range,
                                        ArrayRef<Expr *> Args,
                                        Decl *ContainingDecl);

static bool has_automatic_storage_duration(APValue &Result, ASTContext &C,
                                           MetaActions &Meta, EvalFn Evaluator,
                                           DiagFn Diagnoser,
                                           bool AllowInjection,
                                           QualType ResultTy, SourceRange Range,
                                           ArrayRef<Expr *> Args,
                                           Decl *ContainingDecl);

static bool has_internal_linkage(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_module_linkage(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_external_linkage(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_linkage(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_class_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);

static bool is_namespace_member(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_nonstatic_data_member(APValue &Result, ASTContext &C,
                                     MetaActions &Meta, EvalFn Evaluator,
                                     DiagFn Diagnoser, bool AllowInjection,
                                     QualType ResultTy, SourceRange Range,
                                     ArrayRef<Expr *> Args,
                                     Decl *ContainingDecl);

static bool is_static_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool is_base(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_data_member_spec(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_namespace(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);

static bool is_function(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_variable(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_alias(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_entity_proxy(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);

static bool is_complete_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool has_complete_definition(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);

static bool is_enumerable_type(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_function_template(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_variable_template(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_class_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);

static bool is_alias_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);

static bool is_conversion_function_template(APValue &Result, ASTContext &C,
                                            MetaActions &Meta, EvalFn Evaluator,
                                            DiagFn Diagnoser,
                                            bool AllowInjection,
                                            QualType ResultTy,
                                            SourceRange Range,
                                            ArrayRef<Expr *> Args,
                                            Decl *ContainingDecl);

static bool is_operator_function_template(APValue &Result, ASTContext &C,
                                          MetaActions &Meta, EvalFn Evaluator,
                                          DiagFn Diagnoser, bool AllowInjection,
                                          QualType ResultTy, SourceRange Range,
                                          ArrayRef<Expr *> Args,
                                          Decl *ContainingDecl);

static bool is_literal_operator_template(APValue &Result, ASTContext &C,
                                         MetaActions &Meta, EvalFn Evaluator,
                                         DiagFn Diagnoser, bool AllowInjection,
                                         QualType ResultTy, SourceRange Range,
                                         ArrayRef<Expr *> Args,
                                         Decl *ContainingDecl);

static bool is_constructor_template(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);

static bool is_concept(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_structured_binding(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_value(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_object(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_template_arguments(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_default_member_initializer(APValue &Result, ASTContext &C,
                                           MetaActions &Meta, EvalFn Evaluator,
                                           DiagFn Diagnoser,
                                           bool AllowInjection,
                                           QualType ResultTy, SourceRange Range,
                                           ArrayRef<Expr *> Args,
                                           Decl *ContainingDecl);

static bool is_conversion_function(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_operator_function(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_literal_operator(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_constructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool is_default_constructor(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_copy_constructor(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_move_constructor(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_assignment(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool is_copy_assignment(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_move_assignment(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_destructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool is_special_member_function(APValue &Result, ASTContext &C,
                                       MetaActions &Meta, EvalFn Evaluator,
                                       DiagFn Diagnoser, bool AllowInjection,
                                       QualType ResultTy, SourceRange Range,
                                       ArrayRef<Expr *> Args,
                                       Decl *ContainingDecl);

static bool is_user_provided(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool is_user_declared(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool reflect_result(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool data_member_spec(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool define_aggregate(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);

static bool offset_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool size_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool bit_offset_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool bit_size_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser,
                        bool AllowInjection, QualType ResultTy,
                        SourceRange Range, ArrayRef<Expr *> Args,
                        Decl *ContainingDecl);

static bool alignment_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);

// -----------------------------------------------------------------------------
// P3096 Metafunction declarations
// -----------------------------------------------------------------------------

static bool get_ith_parameter_of(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_ellipsis_parameter(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool has_default_argument(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_explicit_object_parameter(APValue &Result, ASTContext &C,
                                         MetaActions &Meta, EvalFn Evaluator,
                                         DiagFn Diagnoser, bool AllowInjection,
                                         QualType ResultTy, SourceRange Range,
                                         ArrayRef<Expr *> Args,
                                         Decl *ContainingDecl);

static bool is_function_parameter(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool return_type_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool variable_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool get_ith_annotation_of(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_annotation(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool annotate(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl);

                          // =========================
                          // Accessibility API (P3493)
                          // =========================

static bool current_access_context(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_accessible(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);


             // ===================================================
             // Other bespoke functions (not proposed at this time)
             // ===================================================

static bool is_access_specified(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool reflect_invoke(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

             // =================================
             // P3491 string literal manipulation
             // =================================

static bool is_string_literal(APValue &Result, ASTContext &C,
                              MetaActions &Meta, EvalFn Evaluator,
                              DiagFn Diagnoser, bool AllowInjection,
                              QualType ResultTy, SourceRange Range,
                              ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool string_literal_from(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

// -----------------------------------------------------------------------------
// Metafunction table
//
// Order of entries MUST be kept in sync with order of declarations in the
//   <experimental/meta>
// header file.
// -----------------------------------------------------------------------------

// Expression macros
static bool source_text_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool is_binary_operation(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool get_ith_operand_of(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool token_count(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool token_kind_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool operator_of_token(APValue &Result, ASTContext &C,
                              MetaActions &Meta, EvalFn Evaluator,
                              DiagFn Diagnoser, bool AllowInjection,
                              QualType ResultTy, SourceRange Range,
                              ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool identifier_of_token(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool is_constant_expression(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args,
                                   Decl *ContainingDecl);

static bool test_expression(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);

static bool as_lvalue(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool macro_expansion_context(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);

static bool injection_context(APValue &Result, ASTContext &C,
                              MetaActions &Meta, EvalFn Evaluator,
                              DiagFn Diagnoser, bool AllowInjection,
                              QualType ResultTy, SourceRange Range,
                              ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool declaration_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool forwarding_call_for(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool argument_list_for(APValue &Result, ASTContext &C,
                              MetaActions &Meta, EvalFn Evaluator,
                              DiagFn Diagnoser, bool AllowInjection,
                              QualType ResultTy, SourceRange Range,
                              ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parse_declaration(APValue &Result, ASTContext &C,
                              MetaActions &Meta, EvalFn Evaluator,
                              DiagFn Diagnoser, bool AllowInjection,
                              QualType ResultTy, SourceRange Range,
                              ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parse_template_head(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parsed_consumed(APValue &Result, ASTContext &C,
                            MetaActions &Meta, EvalFn Evaluator,
                            DiagFn Diagnoser, bool AllowInjection,
                            QualType ResultTy, SourceRange Range,
                            ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parameter_list_for(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parameter_types_for(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool return_type_for(APValue &Result, ASTContext &C,
                            MetaActions &Meta, EvalFn Evaluator,
                            DiagFn Diagnoser, bool AllowInjection,
                            QualType ResultTy, SourceRange Range,
                            ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool respell(APValue &Result, ASTContext &C,
                    MetaActions &Meta, EvalFn Evaluator,
                    DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool parameters_mention(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool expand_at_instantiation(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);

static bool tokens_join(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool members_gather(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);

static bool tokens_append(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool tokens_subseq(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool default_argument_of(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool lookup(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl);
static bool make_const(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool make_macro(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool unique_id(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool is_complete_declaration(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl);
static bool is_overload_set(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);
static bool make_overload_set(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);

static bool tokens_equal(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);
static bool tokens_find(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool is_unique_id(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl);
static bool operator_form_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl);
static bool has_parent(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool object_parameter_of(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool is_closure_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl);
static bool transform_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl);
static bool display_string_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl);
static bool is_convertible_type(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool token_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool tokens_fill(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl);
static bool tokens_materialize(APValue &Result, ASTContext &C,
                               MetaActions &Meta, EvalFn Evaluator,
                               DiagFn Diagnoser, bool AllowInjection,
                               QualType ResultTy, SourceRange Range,
                               ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool punctuator_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool is_declaration_spec(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl);

static bool make_override(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool make_noexcept(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static bool template_parameter_list_for(APValue &Result, ASTContext &C,
                                        MetaActions &Meta, EvalFn Evaluator,
                                        DiagFn Diagnoser, bool AllowInjection,
                                        QualType ResultTy, SourceRange Range,
                                        ArrayRef<Expr *> Args,
                                        Decl *ContainingDecl);

static bool template_argument_list_for(APValue &Result, ASTContext &C,
                                       MetaActions &Meta, EvalFn Evaluator,
                                       DiagFn Diagnoser, bool AllowInjection,
                                       QualType ResultTy, SourceRange Range,
                                       ArrayRef<Expr *> Args,
                                       Decl *ContainingDecl);

static bool get_ith_token(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl);

static constexpr Metafunction Metafunctions[] = {
    // Kind, MinArgs, MaxArgs, Impl

    // non-exposed metafunctions
    {Metafunction::MFRK_metaInfo, 2, 2, get_begin_enumerator_decl_of},
    {Metafunction::MFRK_metaInfo, 2, 2, get_next_enumerator_decl_of},
    {Metafunction::MFRK_metaInfo, 3, 3, get_ith_base_of},
    {Metafunction::MFRK_metaInfo, 3, 3, get_ith_template_argument_of},
    {Metafunction::MFRK_metaInfo, 2, 2, get_begin_member_decl_of},
    {Metafunction::MFRK_metaInfo, 2, 2, get_next_member_decl_of},
    {Metafunction::MFRK_bool, 1, 1, is_structural_type},
    {Metafunction::MFRK_metaInfo, 1, 1, map_decl_to_entity},

    // exposed metafunctions
    {Metafunction::MFRK_spliceFromArg, 4, 4, identifier_of},
    {Metafunction::MFRK_bool, 1, 1, has_identifier},
    {Metafunction::MFRK_sizeT, 1, 1, operator_of},
    {Metafunction::MFRK_sourceLoc, 1, 1, source_location_of},
    {Metafunction::MFRK_metaInfo, 1, 1, type_of},
    {Metafunction::MFRK_metaInfo, 1, 1, parent_of},
    {Metafunction::MFRK_metaInfo, 1, 1, underlying_entity_of},
    {Metafunction::MFRK_metaInfo, 1, 1, proxied_entity_of},
    {Metafunction::MFRK_metaInfo, 1, 1, object_of},
    {Metafunction::MFRK_metaInfo, 1, 1, constant_of},
    {Metafunction::MFRK_metaInfo, 1, 1, template_of},
    {Metafunction::MFRK_metaInfo, 4, 4, substitute},
    {Metafunction::MFRK_spliceFromArg, 2, 2, extract},
    {Metafunction::MFRK_bool, 1, 1, is_public},
    {Metafunction::MFRK_bool, 1, 1, is_protected},
    {Metafunction::MFRK_bool, 1, 1, is_private},
    {Metafunction::MFRK_bool, 1, 1, is_virtual},
    {Metafunction::MFRK_bool, 1, 1, is_pure_virtual},
    {Metafunction::MFRK_bool, 1, 1, is_override},
    {Metafunction::MFRK_bool, 1, 1, is_deleted},
    {Metafunction::MFRK_bool, 1, 1, is_defaulted},
    {Metafunction::MFRK_bool, 1, 1, is_explicit},
    {Metafunction::MFRK_bool, 1, 1, is_noexcept},
    {Metafunction::MFRK_bool, 1, 1, is_bit_field},
    {Metafunction::MFRK_bool, 1, 1, is_enumerator},
    {Metafunction::MFRK_bool, 1, 1, is_final},
    {Metafunction::MFRK_bool, 1, 1, is_const},
    {Metafunction::MFRK_bool, 1, 1, is_volatile},
    {Metafunction::MFRK_bool, 1, 1, is_mutable_member},
    {Metafunction::MFRK_bool, 1, 1, is_lvalue_reference_qualified},
    {Metafunction::MFRK_bool, 1, 1, is_rvalue_reference_qualified},
    {Metafunction::MFRK_bool, 1, 1, has_static_storage_duration},
    {Metafunction::MFRK_bool, 1, 1, has_thread_storage_duration},
    {Metafunction::MFRK_bool, 1, 1, has_automatic_storage_duration},
    {Metafunction::MFRK_bool, 1, 1, has_internal_linkage},
    {Metafunction::MFRK_bool, 1, 1, has_module_linkage},
    {Metafunction::MFRK_bool, 1, 1, has_external_linkage},
    {Metafunction::MFRK_bool, 1, 1, has_linkage},
    {Metafunction::MFRK_bool, 1, 1, is_class_member},
    {Metafunction::MFRK_bool, 1, 1, is_namespace_member},
    {Metafunction::MFRK_bool, 1, 1, is_nonstatic_data_member},
    {Metafunction::MFRK_bool, 1, 1, is_static_member},
    {Metafunction::MFRK_bool, 1, 1, is_base},
    {Metafunction::MFRK_bool, 1, 1, is_data_member_spec},
    {Metafunction::MFRK_bool, 1, 1, is_namespace},
    {Metafunction::MFRK_bool, 1, 1, is_function},
    {Metafunction::MFRK_bool, 1, 1, is_variable},
    {Metafunction::MFRK_bool, 1, 1, is_type},
    {Metafunction::MFRK_bool, 1, 1, is_alias},
    {Metafunction::MFRK_bool, 1, 1, is_entity_proxy},
    {Metafunction::MFRK_bool, 1, 1, is_complete_type},
    {Metafunction::MFRK_bool, 1, 1, has_complete_definition},
    {Metafunction::MFRK_bool, 1, 1, is_enumerable_type},
    {Metafunction::MFRK_bool, 1, 1, is_template},
    {Metafunction::MFRK_bool, 1, 1, is_function_template},
    {Metafunction::MFRK_bool, 1, 1, is_variable_template},
    {Metafunction::MFRK_bool, 1, 1, is_class_template},
    {Metafunction::MFRK_bool, 1, 1, is_alias_template},
    {Metafunction::MFRK_bool, 1, 1, is_conversion_function_template},
    {Metafunction::MFRK_bool, 1, 1, is_operator_function_template},
    {Metafunction::MFRK_bool, 1, 1, is_literal_operator_template},
    {Metafunction::MFRK_bool, 1, 1, is_constructor_template},
    {Metafunction::MFRK_bool, 1, 1, is_concept},
    {Metafunction::MFRK_bool, 1, 1, is_structured_binding},
    {Metafunction::MFRK_bool, 1, 1, is_value},
    {Metafunction::MFRK_bool, 1, 1, is_object},
    {Metafunction::MFRK_bool, 1, 1, has_template_arguments},
    {Metafunction::MFRK_bool, 1, 1, has_default_member_initializer},
    {Metafunction::MFRK_bool, 1, 1, is_conversion_function},
    {Metafunction::MFRK_bool, 1, 1, is_operator_function},
    {Metafunction::MFRK_bool, 1, 1, is_literal_operator},
    {Metafunction::MFRK_bool, 1, 1, is_constructor},
    {Metafunction::MFRK_bool, 1, 1, is_default_constructor},
    {Metafunction::MFRK_bool, 1, 1, is_copy_constructor},
    {Metafunction::MFRK_bool, 1, 1, is_move_constructor},
    {Metafunction::MFRK_bool, 1, 1, is_assignment},
    {Metafunction::MFRK_bool, 1, 1, is_copy_assignment},
    {Metafunction::MFRK_bool, 1, 1, is_move_assignment},
    {Metafunction::MFRK_bool, 1, 1, is_destructor},
    {Metafunction::MFRK_bool, 1, 1, is_special_member_function},
    {Metafunction::MFRK_bool, 1, 1, is_user_provided},
    {Metafunction::MFRK_bool, 1, 1, is_user_declared},
    {Metafunction::MFRK_metaInfo, 2, 2, reflect_result},
    {Metafunction::MFRK_metaInfo, 10, 10, data_member_spec},
    {Metafunction::MFRK_metaInfo, 3, 3, define_aggregate},
    {Metafunction::MFRK_spliceFromArg, 2, 2, offset_of},
    {Metafunction::MFRK_sizeT, 1, 1, size_of},
    {Metafunction::MFRK_spliceFromArg, 2, 2, bit_offset_of},
    {Metafunction::MFRK_sizeT, 1, 1, bit_size_of},
    {Metafunction::MFRK_sizeT, 1, 1, alignment_of},

    // P3096 metafunction extensions
    {Metafunction::MFRK_metaInfo, 3, 3, get_ith_parameter_of},
    {Metafunction::MFRK_bool, 1, 1, has_ellipsis_parameter},
    {Metafunction::MFRK_bool, 1, 1, has_default_argument},
    {Metafunction::MFRK_bool, 1, 1, is_explicit_object_parameter},
    {Metafunction::MFRK_bool, 1, 1, is_function_parameter},
    {Metafunction::MFRK_metaInfo, 1, 1, return_type_of},
    {Metafunction::MFRK_metaInfo, 1, 1, variable_of},

    // P3394 annotation metafunction extensions
    {Metafunction::MFRK_metaInfo, 3, 3, get_ith_annotation_of},
    {Metafunction::MFRK_bool, 1, 1, is_annotation},
    {Metafunction::MFRK_metaInfo, 2, 2, annotate},

    // P3493 accessibility extensions
    {Metafunction::MFRK_metaInfo, 0, 0, current_access_context},
    {Metafunction::MFRK_bool, 3, 3, is_accessible},

    // Other bespoke functions (not proposed at this time)
    {Metafunction::MFRK_bool, 1, 1, is_access_specified},
    {Metafunction::MFRK_metaInfo, 5, 5, reflect_invoke},

    // P3491 string literal manipulation
    {Metafunction::MFRK_bool, 1, 1, is_string_literal},
    {Metafunction::MFRK_charPtr, 1, 1, string_literal_from},

    // Expression macros
    {Metafunction::MFRK_spliceFromArg, 2, 2, source_text_of},
    {Metafunction::MFRK_bool, 1, 1, is_binary_operation},
    {Metafunction::MFRK_metaInfo, 2, 2, get_ith_operand_of},
    {Metafunction::MFRK_sizeT, 1, 1, token_count},
    {Metafunction::MFRK_token, 2, 2, get_ith_token},
    {Metafunction::MFRK_sizeT, 1, 1, token_kind_of},
    {Metafunction::MFRK_sizeT, 1, 1, operator_of_token},
    {Metafunction::MFRK_spliceFromArg, 3, 3, identifier_of_token},
    {Metafunction::MFRK_bool, 1, 1, is_constant_expression},
    {Metafunction::MFRK_metaInfo, 1, 1, test_expression},
    {Metafunction::MFRK_metaInfo, 1, 1, as_lvalue},
    {Metafunction::MFRK_metaInfo, 0, 0, macro_expansion_context,
     /*WantsMacroExpansionContext=*/true},
    {Metafunction::MFRK_metaInfo, 9, 9, declaration_of},
    {Metafunction::MFRK_tokenSequence, 3, 3, forwarding_call_for},
    {Metafunction::MFRK_bool, 1, 1, is_declaration_spec},
    {Metafunction::MFRK_metaInfo, 1, 1, make_override},
    {Metafunction::MFRK_metaInfo, 1, 1, make_noexcept},
    {Metafunction::MFRK_tokenSequence, 2, 2, template_parameter_list_for},
    {Metafunction::MFRK_tokenSequence, 1, 1, template_argument_list_for},
    {Metafunction::MFRK_tokenSequence, 2, 2, argument_list_for},
    {Metafunction::MFRK_bool, 0, 0, expand_at_instantiation,
     /*WantsMacroExpansionContext=*/true},
    {Metafunction::MFRK_sizeT, 1, 1, punctuator_of},
    {Metafunction::MFRK_tokenSequence, 2, 2, tokens_join},
    {Metafunction::MFRK_sizeT, 2, 2, tokens_fill},
    {Metafunction::MFRK_tokenPtr, 1, 1, tokens_materialize},
    {Metafunction::MFRK_sizeT, 6, 6, members_gather},
    {Metafunction::MFRK_tokenSequence, 2, 2, tokens_append},
    {Metafunction::MFRK_tokenSequence, 3, 3, tokens_subseq},
    {Metafunction::MFRK_token, 0, 0, token_type},
    {Metafunction::MFRK_bool, 2, 2, tokens_equal},
    {Metafunction::MFRK_metaInfo, 1, 1, default_argument_of},
    {Metafunction::MFRK_bool, 1, 1, is_overload_set},
    {Metafunction::MFRK_metaInfo, 2, 2, make_overload_set},
    {Metafunction::MFRK_metaInfo, 6, 6, lookup},
    {Metafunction::MFRK_metaInfo, 1, 1, make_const},
    {Metafunction::MFRK_metaInfo, 1, 1, make_macro},
    {Metafunction::MFRK_token, 1, 1, unique_id},
    {Metafunction::MFRK_bool, 1, 1, is_complete_declaration},
    {Metafunction::MFRK_sizeT, 4, 4, tokens_find},
    {Metafunction::MFRK_bool, 1, 1, is_unique_id},
    {Metafunction::MFRK_sizeT, 1, 1, operator_form_of},
    {Metafunction::MFRK_bool, 1, 1, has_parent},
    {Metafunction::MFRK_metaInfo, 1, 1, object_parameter_of},
    {Metafunction::MFRK_bool, 1, 1, is_closure_type},
    {Metafunction::MFRK_metaInfo, 2, 2, transform_type},
    {Metafunction::MFRK_spliceFromArg, 3, 3, display_string_of},
    {Metafunction::MFRK_bool, 3, 3, is_convertible_type},
    {Metafunction::MFRK_metaInfo, 0, 0, injection_context},
    {Metafunction::MFRK_metaInfo, 6, 6, parse_declaration},
    {Metafunction::MFRK_metaInfo, 3, 3, parse_template_head},
    {Metafunction::MFRK_sizeT, 1, 1, parsed_consumed},
    {Metafunction::MFRK_tokenSequence, 2, 2, parameter_list_for},
    {Metafunction::MFRK_tokenSequence, 1, 1, parameter_types_for},
    {Metafunction::MFRK_tokenSequence, 1, 1, return_type_for},
    {Metafunction::MFRK_metaInfo, 5, 5, respell},
    {Metafunction::MFRK_bool, 3, 3, parameters_mention},
};
constexpr const unsigned NumMetafunctions = sizeof(Metafunctions) /
                                            sizeof(Metafunction);


// -----------------------------------------------------------------------------
// class Metafunction implementation
// -----------------------------------------------------------------------------

bool Metafunction::evaluate(APValue &Result, ASTContext &C,
                            MetaActions &Meta, EvalFn Evaluator,
                            DiagFn Diagnoser, bool AllowInjection,
                            QualType ResultTy, SourceRange Range,
                            ArrayRef<Expr *> Args, Decl *ContainingDecl) const {
  return ImplFn(Result, C, Meta, Evaluator, Diagnoser, AllowInjection, ResultTy,
                Range, Args, ContainingDecl);
}

bool Metafunction::isSafeOnValueDependentExpressions() const {
  return ImplFn == source_text_of || ImplFn == source_location_of ||
         ImplFn == type_of || ImplFn == is_binary_operation ||
         ImplFn == operator_of || ImplFn == get_ith_operand_of;
}

Metafunction::TokenArrayOp Metafunction::getTokenArrayOp() const {
  if (ImplFn == tokens_join)
    return TokenArrayOp::Join;
  if (ImplFn == tokens_fill)
    return TokenArrayOp::Fill;
  return TokenArrayOp::None;
}

bool Metafunction::isMemberGather() const { return ImplFn == members_gather; }

unsigned Metafunction::getReflectResultID() {
  for (unsigned ID = 0; ID != NumMetafunctions; ++ID)
    if (Metafunctions[ID].ImplFn == reflect_result)
      return ID;
  llvm_unreachable("reflect_result is not a metafunction");
}

bool Metafunction::Lookup(unsigned ID, const Metafunction *&result) {
  if (ID >= NumMetafunctions)
    return true;

  result = &Metafunctions[ID];
  return false;
}


// -----------------------------------------------------------------------------
// Metafunction helper functions
// -----------------------------------------------------------------------------

static APValue makeBool(ASTContext &C, bool B) {
  return APValue(C.MakeIntValue(B, C.BoolTy));
}

static APValue makeReflection(std::nullptr_t) {
  return APValue(ReflectionKind::Null, nullptr);
}

static APValue makeReflection(QualType QT) {
  return APValue(ReflectionKind::Type, QT.getAsOpaquePtr());
}

static APValue makeReflection(Decl *D) {
  if (isa<NamespaceDecl>(D) || isa<NamespaceAliasDecl>(D) ||
      isa<TranslationUnitDecl>(D))
    return APValue(ReflectionKind::Namespace, D);
  else if (isa<TemplateDecl>(D))
    return APValue(ReflectionKind::Template, D);
  else if (isa<UsingShadowDecl>(D))
    return APValue(ReflectionKind::EntityProxy, D);
  else if (isa<ParmVarDecl>(D))
    return APValue(ReflectionKind::Parameter, D);

  return APValue(ReflectionKind::Declaration, D);
}

static APValue makeReflection(TemplateName TName) {
  return APValue(ReflectionKind::Template, TName.getAsVoidPointer());
}

static APValue makeReflection(CXXBaseSpecifier *Base) {
  return APValue(ReflectionKind::BaseSpecifier, Base);
}

static APValue makeReflection(TagDataMemberSpec *TDMS) {
  return APValue(ReflectionKind::DataMemberSpec, TDMS);
}

static APValue makeReflection(FunctionDeclSpec *FDS) {
  return APValue(ReflectionKind::DeclarationSpec, FDS);
}

static APValue makeReflection(CXX26AnnotationAttr *A) {
  return APValue(ReflectionKind::Annotation, A);
}

static Expr *makeStrLiteral(StringRef Str, ASTContext &C, bool Utf8) {
  QualType ConstCharTy = (Utf8 ? C.Char8Ty : C.CharTy).withConst();

  // Get the type for 'const char[Str.size()]'.
  QualType StrLitTy =
        C.getConstantArrayType(ConstCharTy, llvm::APInt(32, Str.size() + 1),
                               nullptr, ArraySizeModifier::Normal, 0);

  // Create a string literal having type 'const char [Str.size()]'.
  StringLiteralKind SLK = Utf8 ? StringLiteralKind::UTF8 :
                                 StringLiteralKind::Ordinary;
  return StringLiteral::Create(C, Str, SLK, false, StrLitTy, SourceLocation{});
}

static bool SetAndSucceed(APValue &Out, const APValue &Result) {
  Out = Result;
  return false;
}

static TemplateName findTemplateOfDecl(const Decl *D) {
  TemplateDecl *TDecl = nullptr;
  if (const auto *FD = dyn_cast<FunctionDecl>(D)) {
    if (FunctionTemplateSpecializationInfo *Info =
        FD->getTemplateSpecializationInfo())
      TDecl = Info->getTemplate();
  } else if (const auto *VD = dyn_cast<VarDecl>(D)) {
    if (const auto *P = VD->getTemplateInstantiationPattern())
      VD = P;
    TDecl = VD->getDescribedVarTemplate();
  }
  assert(!isa<ClassTemplateSpecializationDecl>(D) &&
         "use findTemplateOfType instead");
  return TDecl ? TemplateName(TDecl) : TemplateName();
}

static TemplateName findTemplateOfType(QualType QT) {

  if (auto *TST = dyn_cast<TemplateSpecializationType>(QT)) {
    TemplateName TName = TST->getTemplateName();
    if (TName.getKind() == TemplateName::QualifiedTemplate)
      TName = TName.getAsQualifiedTemplateName()->getUnderlyingTemplate();
    return TName;
  }

  if (auto *CXXRD = QT->getAsCXXRecordDecl())
    if (auto *CTSD = dyn_cast<ClassTemplateSpecializationDecl>(CXXRD))
      return TemplateName(CTSD->getSpecializedTemplate());

  return TemplateName();
}

static void getTemplateName(std::string &Result, ASTContext &C,
                            TemplateName TName) {
  PrintingPolicy PP = C.getPrintingPolicy();
  {
    llvm::raw_string_ostream NameOut(Result);
    TName.print(NameOut, PP, TemplateName::Qualified::None);
  }
}

static void getDeclName(std::string &Result, ASTContext &C, Decl *D) {
  if (TemplateName TName = findTemplateOfDecl(D); !TName.isNull())
    return getTemplateName(Result, C, TName);

  PrintingPolicy PP = C.getPrintingPolicy();
  {
    llvm::raw_string_ostream NameOut(Result);
    if (auto *ND = dyn_cast<NamedDecl>(D);
        ND && !isa<TemplateParamObjectDecl>(D))
      ND->printName(NameOut, PP);
  }
}

static bool getParameterName(ParmVarDecl *PVD, std::string &Out) {
  // Parameters instantiated from function parameter packs are not considered
  // to have identifiers.
  if (auto STTPT = dyn_cast<SubstTemplateTypeParmType>(PVD->getType());
      STTPT && STTPT->getPackIndex())
    return true;

  // An implicit object parameter is never named.
  if (PVD->isImplicitObjectParameter()) {
    Out.clear();
    return true;
  }

  unsigned ParamIdx = PVD->getFunctionScopeIndex();

  // TODO(P2996): This will crash if we're in the trailing requires-clause of
  // a function declaration, since the DeclContext is not the function but the
  // TranslationUnitDecl.
  FunctionDecl *FD = cast<FunctionDecl>(PVD->getDeclContext());
  FD = FD->getMostRecentDecl();
  PVD = FD->getParamDecl(ParamIdx);

  bool Consistent = true;
  StringRef FirstNameSeen = PVD->getName();

  while (PVD) {
    FD = cast<FunctionDecl>(PVD->getDeclContext());
    FD = FD->getPreviousDecl();
    if (!FD) {
      Out = FirstNameSeen;
      return true;
    }

    PVD = FD->getParamDecl(ParamIdx);
    assert(PVD);
    if (IdentifierInfo *II = PVD->getIdentifier()) {
      if (FirstNameSeen.empty()) {
        FirstNameSeen = II->getName();
      } else if (II->getName() != FirstNameSeen) {
        Consistent = false;
        break;
      }
    }
  }
  Out = FirstNameSeen;
  return Consistent;
}

static ParmVarDecl *getMostRecentParmVarDecl(ParmVarDecl *PVD) {
  // All declarations of a function share their implicit object parameter.
  if (PVD->isImplicitObjectParameter())
    return PVD;

  // TODO(P2996): This will crash if we're in the trailing requires-clause of
  // a function declaration, since the DeclContext is not the function but the
  // TranslationUnitDecl.
  FunctionDecl *FD = cast<FunctionDecl>(PVD->getDeclContext());
  FD = FD->getMostRecentDecl();
  return FD->getParamDecl(PVD->getFunctionScopeIndex());
}

static NamedDecl *findTypeDecl(QualType QT) {

  // Get the type's declaration.
  NamedDecl *D = nullptr;
  if (auto *TDT = dyn_cast<TypedefType>(QT))
    D = TDT->getDecl();
  else if (auto *UT = dyn_cast<UsingType>(QT))
    D = UT->getDecl();
  else if (auto *TD = QT->getAsTagDecl())
    return TD;
  else if (auto *TT = dyn_cast<TagType>(QT))
    D = TT->getDecl();
  else if (auto *UUTD = dyn_cast<UnresolvedUsingType>(QT))
    D = UUTD->getDecl();
  else if (auto *TS = dyn_cast<TemplateSpecializationType>(QT)) {
    if (auto *CTD = dyn_cast<ClassTemplateDecl>(
          TS->getTemplateName().getAsTemplateDecl())) {
      void *InsertPos;
      D = CTD->findSpecialization(TS->template_arguments(), InsertPos);
    }
  } else if (auto *STTP = dyn_cast<SubstTemplateTypeParmType>(QT))
    D = findTypeDecl(STTP->getReplacementType());
  else if (auto *ICNT = dyn_cast<InjectedClassNameType>(QT))
    D = ICNT->getDecl();
  else if (auto *DTT = dyn_cast<DecltypeType>(QT))
    D = findTypeDecl(DTT->getUnderlyingType());

  return D;
}

static bool findTypeDeclLoc(APValue &Result, ASTContext &C, EvalFn Evaluator,
                            QualType ResultTy, QualType QT) {

  // Get the type's declaration.
  NamedDecl *D = const_cast<NamedDecl *>(findTypeDecl(QT));

  SourceLocExpr *SLE =
          new (C) SourceLocExpr(C, SourceLocIdentKind::SourceLocStruct,
                                ResultTy,
                                D ? D->getLocation() : SourceLocation(),
                                SourceLocation(),
                                D ? D->getDeclContext() : nullptr);

  return !Evaluator(Result, SLE, true);
}

static bool findDeclLoc(APValue &Result, ASTContext &C, EvalFn Evaluator,
                        QualType ResultTy, Decl *D) {
  SourceLocExpr *SLE =
          new (C) SourceLocExpr(C, SourceLocIdentKind::SourceLocStruct,
                                ResultTy,
                                D ? D->getLocation() : SourceLocation(),
                                SourceLocation(),
                                D ? D->getDeclContext() : nullptr);
  return !Evaluator(Result, SLE, true);
}

static bool findBaseSpecLoc(APValue &Result, ASTContext &C, EvalFn Evaluator,
                            QualType ResultTy, CXXBaseSpecifier *B) {
  SourceLocExpr *SLE =
          new (C) SourceLocExpr(C, SourceLocIdentKind::SourceLocStruct,
                                ResultTy, B->getBeginLoc(), SourceLocation(),
                                B->getDerived());
  return !Evaluator(Result, SLE, true);
}

static bool findAnnotLoc(APValue &Result, ASTContext &C, EvalFn Evaluator,
                         QualType ResultTy, CXX26AnnotationAttr *A) {
  SourceLocExpr *SLE =
          new (C) SourceLocExpr(C, SourceLocIdentKind::SourceLocStruct,
                                ResultTy, A->getEqLoc(), SourceLocation(),
                                nullptr);
  return !Evaluator(Result, SLE, true);
}

static QualType desugarType(QualType QT, bool UnwrapAliases, bool DropCV,
                            bool DropRefs) {
  bool IsConst = QT.isConstQualified();
  bool IsVolatile = QT.isVolatileQualified();

  while (true) {
    QT = QualType(QT.getTypePtr(), 0);
    if (auto *TDT = dyn_cast<TypedefType>(QT); TDT && UnwrapAliases)
      QT = TDT->desugar();
    else if (auto *UT = dyn_cast<UsingType>(QT); UT && UnwrapAliases)
      QT = UT->desugar();
    else if (auto *TST = dyn_cast<TemplateSpecializationType>(QT);
             TST && UnwrapAliases && TST->isTypeAlias())
      QT = TST->getAliasedType();
    // An undeduced 'auto' desugars to itself; stop there rather than loop.
    else if (auto *AT = dyn_cast<AutoType>(QT); AT && AT->isDeduced())
      QT = AT->desugar();
    else if (auto *RT = dyn_cast<ReferenceType>(QT); RT && DropRefs)
      QT = RT->getPointeeType();
    else if (auto *STTP = dyn_cast<SubstTemplateTypeParmType>(QT))
      QT = STTP->getReplacementType();
    else if (auto *RST = dyn_cast<ReflectionSpliceType>(QT))
      QT = RST->desugar();
    else
      break;
  }

  if (!DropCV) {
    if (IsConst)
      QT = QT.withConst();
    if (IsVolatile)
      QT = QT.withVolatile();
  }
  return QT;
}

static bool isTypeAlias(QualType QT) {

  // If it's a TypedefType, it's an alias.
  return QT->isTypedefNameType();
}

static void expandTemplateArgPacks(ArrayRef<TemplateArgument> Args,
                                   SmallVectorImpl<TemplateArgument> &Out) {
  for (const TemplateArgument &Arg : Args)
    if (Arg.getKind() == TemplateArgument::Pack)
      for (const TemplateArgument &TA : Arg.getPackAsArray())
        Out.push_back(TA);
    else
      Out.push_back(Arg);
}

bool getTemplateArgumentsFromType(QualType QT,
                                  SmallVectorImpl<TemplateArgument> &Out) {
  // Obtain the template arguments from the Type* representation
  if (auto asTmplSpecialization = QT->getAs<TemplateSpecializationType>())
    expandTemplateArgPacks(asTmplSpecialization->template_arguments(), Out);
  else if (auto *CTSD = dyn_cast_or_null<ClassTemplateSpecializationDecl>(
        QT->getAsRecordDecl()))
    expandTemplateArgPacks(CTSD->getTemplateArgs().asArray(), Out);
  else
    return true;

  return false;
}

bool getTemplateArgumentsFromDecl(Decl* D,
                                  SmallVectorImpl<TemplateArgument> &Out) {
  if (auto FD = dyn_cast<FunctionDecl>(D)) {
    if (auto templArgs = FD->getTemplateSpecializationArgs()) {
      expandTemplateArgPacks(templArgs->asArray(), Out);
      return false;
    }
  } else if (auto VTSD = dyn_cast<VarTemplateSpecializationDecl>(D)) {
    expandTemplateArgPacks(VTSD->getTemplateArgs().asArray(), Out);
    return false;
  }
  return true;
}

static APValue getNthTemplateArgument(ASTContext &C,
                                      ArrayRef<TemplateArgument> templateArgs,
                                      EvalFn Evaluator, APValue Sentinel,
                                      size_t Idx) {
  if (Idx >= templateArgs.size())
    return Sentinel;

  const auto& templArgument = templateArgs[Idx];
  switch (templArgument.getKind()) {
    case TemplateArgument::Type:
      return makeReflection(templArgument.getAsType());
    case TemplateArgument::Expression: {
      Expr *TExpr = templArgument.getAsExpr();

      APValue ArgResult;
      bool success = Evaluator(ArgResult, TExpr, !TExpr->isLValue());
      assert(success);

      return ArgResult.Lift(TExpr->getType());
    }
    case TemplateArgument::Template: {
      TemplateName TName = templArgument.getAsTemplate();
      if (TName.getKind() == TemplateName::QualifiedTemplate)
        TName = TName.getAsQualifiedTemplateName()->getUnderlyingTemplate();
      return makeReflection(TName);
    } case TemplateArgument::Declaration:
      return makeReflection(templArgument.getAsDecl());
    case TemplateArgument::NullPtr: {
      APValue NullPtrValue((ValueDecl *)nullptr,
                           CharUnits::fromQuantity(C.getTargetNullPointerValue(
                                   templArgument.getNullPtrType())),
                           APValue::NoLValuePath(),
                           /*IsNullPtr=*/true);
      return NullPtrValue.Lift(templArgument.getNullPtrType());
    }
    case TemplateArgument::StructuralValue: {
      APValue SV = templArgument.getAsStructuralValue();
      // P4340 ext: a class-type argument holding an lvalue designates the
      // subobject a user-provided 'operator template' returned: an object.
      if (templArgument.getStructuralValueType()->isRecordType() &&
          SV.isLValue())
        return SV.Lift(QualType{});
      return SV.Lift(templArgument.getStructuralValueType());
    }
    case TemplateArgument::Integral: {
      APValue IV(templArgument.getAsIntegral());
      return IV.Lift(templArgument.getIntegralType());
    }
    case TemplateArgument::Pack:
      llvm_unreachable("Packs should be expanded before calling this");

    // Could not get a test case to hit one of the below
    case TemplateArgument::Null:
      llvm_unreachable("TemplateArgument::Null not supported");
    case TemplateArgument::TemplateExpansion:
      llvm_unreachable("TemplateArgument::TemplateExpansion not supported");
  }
  llvm_unreachable("Unknown template argument type");
}

static bool isTemplateSpecialization(QualType QT) {
  if (isa<UsingType>(QT) || isa<TypedefType>(QT))
    return false;

  return isa<TemplateSpecializationType>(QT) ||
      isa_and_nonnull<ClassTemplateSpecializationDecl>(
          QT->getAsCXXRecordDecl());
}

static size_t getBitOffsetOfField(ASTContext &C, const FieldDecl *FD) {
  const RecordDecl *Parent = FD->getParent();
  assert(Parent && "no parent for field!");

  const ASTRecordLayout &Layout = C.getASTRecordLayout(Parent);
  return Layout.getFieldOffset(FD->getFieldIndex());
}

static size_t getOffsetOfBase(ASTContext &C, const CXXBaseSpecifier *Base) {
  const CXXRecordDecl *Derived = Base->getDerived();
  assert(Derived && "no parent for field!");

  const ASTRecordLayout &Layout = C.getASTRecordLayout(Derived);

  QualType BaseQT = Base->getType();
  BaseQT = desugarType(BaseQT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                       /*DropRefs=*/false);
  CXXRecordDecl *RD = BaseQT->getAsCXXRecordDecl();
  assert(RD && "base isn't a record type?");

  if (Base->isVirtual())
    return Layout.getVBaseClassOffset(RD).getQuantity();
  else
    return Layout.getBaseClassOffset(RD).getQuantity();
}

static bool ensureDeclared(ASTContext &C, QualType QT, SourceLocation SpecLoc) {

  // Get the type's declaration.
  if (auto *TS = dyn_cast<TemplateSpecializationType>(QT)) {
    if (auto *CTD = dyn_cast<ClassTemplateDecl>(
          TS->getTemplateName().getAsTemplateDecl())) {
      void *InsertPos;
      if (!CTD->findSpecialization(TS->template_arguments(), InsertPos)) {
        ClassTemplateSpecializationDecl *D =
            ClassTemplateSpecializationDecl::Create(
                C, CTD->getTemplatedDecl()->getTagKind(),
                CTD->getDeclContext(), SpecLoc, SpecLoc,  CTD,
                TS->template_arguments(), false, nullptr);
        if (!D)
          return false;

        CTD->AddSpecialization(D, InsertPos);
      }
    }
  }
  return true;
}

// Parts of a function's declaration can be unknown at a point where the
// function can already be reflected: the body of a member function defined in
// its class (from which a placeholder return type is deduced), its
// noexcept-specifier, and its default arguments are parsed only once the
// outermost enclosing class is complete, and what a function defaulted in its
// class is (deleted or not, and its implicit exception specification) is
// determined only once that class is. A query whose answer depends on such a
// part is not a constant expression -- rather than an answer that later
// changes. is_complete_declaration says whether any part is unknown.

// What a query about a part that isn't known yet would ask (for
// metafn_not_yet_known).
enum NotYetKnownQuery : unsigned {
  NYK_Type,
  NYK_Noexcept,
  NYK_Deleted,
  NYK_DefaultArgument,
  NYK_Address,
};

// Why it isn't known yet (for metafn_not_yet_known).
enum NotYetKnownReason : unsigned {
  NYK_UndeducedReturnType,
  NYK_UnparsedNoexcept,
  NYK_DefaultedInIncompleteClass,
  NYK_UnparsedDefaultArgument,
  NYK_UnresolvedNoexcept,
};

// Whether FD's definition is written but not yet processed: the body of a
// member function defined in its class is parsed once the outermost
// enclosing class is complete (and that of a member of a class template
// specialization is instantiated once the specialization is). Its
// placeholder return type, if any, will then be deduced.
static bool hasPendingDefinition(const FunctionDecl *FD) {
  if (FD->willHaveBody())
    return true;
  if (const FunctionDecl *Pattern = FD->getTemplateInstantiationPattern())
    if (auto *RD = dyn_cast<CXXRecordDecl>(FD->getLexicalDeclContext());
        RD && RD->isBeingDefined())
      return Pattern->isDefined() || Pattern->willHaveBody();
  return false;
}

// Whether FD is defaulted on its first declaration, in a class that is still
// being defined: whether it's deleted, and its implicit exception
// specification, are determined once the class is complete.
static bool isPendingDefaultedFunction(const FunctionDecl *FD) {
  const FunctionDecl *First = FD->getCanonicalDecl();
  if (!First->isExplicitlyDefaulted())
    return false;
  auto *RD = dyn_cast<CXXRecordDecl>(First->getLexicalDeclContext());
  return RD && RD->isBeingDefined();
}

// Whether FD's return type is a placeholder not deduced yet. (That of a member
// of a class template specialization is deduced now, instantiating its
// definition, if it can be.)
static bool hasUndeducedReturnType(MetaActions &Meta, FunctionDecl *FD,
                                   SourceLocation Loc) {
  return !Meta.EnsureDeducedReturnType(FD, Loc);
}

// Why FD's exception specification isn't known yet, if it isn't. (One to be
// instantiated or computed is, now.)
static std::optional<NotYetKnownReason>
pendingExceptionSpec(MetaActions &Meta, FunctionDecl *FD, SourceLocation Loc) {
  auto EST = [FD] {
    return FD->getType()->castAs<FunctionProtoType>()->getExceptionSpecType();
  };
  if (EST() == EST_Unparsed)
    return NYK_UnparsedNoexcept;
  if (EST() == EST_None && isPendingDefaultedFunction(FD))
    return NYK_DefaultedInIncompleteClass;
  Meta.EnsureInstantiationOfExceptionSpec(Loc, FD);
  if (isUnresolvedExceptionSpec(EST()))
    return NYK_UnresolvedNoexcept;
  return std::nullopt;
}

// Why FD's type isn't known yet, if it isn't.
static std::optional<NotYetKnownReason>
pendingType(MetaActions &Meta, FunctionDecl *FD, SourceLocation Loc) {
  if (hasUndeducedReturnType(Meta, FD, Loc))
    return NYK_UndeducedReturnType;
  return pendingExceptionSpec(Meta, FD, Loc);
}

static bool DiagnoseNotYetKnown(DiagFn Diagnoser, SourceRange Range,
                                NotYetKnownQuery Query, const NamedDecl *D,
                                NotYetKnownReason Why) {
  return Diagnoser(Range.getBegin(), diag::metafn_not_yet_known)
         << unsigned(Query) << D << unsigned(Why) << Range;
}

// The context whose members D is among (looking through linkage
// specifications, and across the blocks of a namespace).
static DeclContext *memberContextOf(Decl *D) {
  return D->getDeclContext()->getRedeclContext()->getPrimaryContext();
}

// Whether iterating the members of D's context (findIterableMember) visits D.
// A declaration in (a block of) its context is on that block's list of
// declarations. One elsewhere, e.g. a definition with a qualified name, is on
// its namespace's list of such declarations (see DeclContext::addHiddenDecl).
// A friend declaration, or one at block scope, is on neither.
static bool isVisitedAsMember(Decl *D) {
  if (D->isLocalExternDecl() || !D->getLexicalDeclContext()->containsDecl(D))
    return false;
  return D->getDeclContext() == D->getLexicalDeclContext() ||
         isa<NamespaceDecl>(D->getDeclContext());
}

static bool isReflectableDecl(MetaActions &Meta, ASTContext &C, Decl *D,
                              SourceLocation Loc) {
  assert(D && "null declaration");

  // Of the declarations of an entity that iterating its context's members
  // visits, only the first represents it.
  for (Decl *I = D->getPreviousDecl(); I; I = I->getPreviousDecl())
    if (memberContextOf(I) == memberContextOf(D) && isVisitedAsMember(I))
      return false;

  if (D->isLocalExternDecl())
    return false;

  // std::meta::token_sequence's storage is the compiler's, not a member a
  // program can see.
  if (auto *FD = dyn_cast<FieldDecl>(D); FD && FD->isImplicit() &&
                                         FD->getType()->isTokenSequenceType() &&
                                         C.getCanonicalTagType(FD->getParent())
                                             .getTypePtr()
                                             ->isStdMetaTokenSequenceType())
    return false;

  if (isa<NamespaceAliasDecl>(D))
    return true;

  if (!isa<VarDecl, FunctionDecl, TypeDecl, FieldDecl, TemplateDecl,
           NamespaceDecl, NamespaceAliasDecl, TranslationUnitDecl,
           UsingShadowDecl>(D))
    return false;

  if (isa<UsingShadowDecl>(D) && !C.getLangOpts().EntityProxyReflection)
    return false;

  if (auto *Class = dyn_cast<CXXRecordDecl>(D))
    if (Class->isInjectedClassName() || Class->isLambda())
      return false;

  if (auto *FD = dyn_cast<FunctionDecl>(D)) {
    // A function whose type contains an undeduced placeholder is not
    // members-of-representable. A member of a class template specialization
    // has its return type deduced only when its definition is instantiated;
    // do that now, so the result doesn't depend on whether the specialization
    // happened to be instantiated before the query.
    //
    // (An extension:) But one whose definition is written, and just not yet
    // processed, is: it exists, and only what depends on its return type
    // isn't known yet (see pendingType).
    for (auto *R = FD->getMostRecentDecl(); R; R = R->getPreviousDecl()) {
      if (Meta.HasSatisfiedConstraints(R) &&
          (Meta.EnsureDeducedReturnType(R, Loc) || hasPendingDefinition(R)))
        return true;
    }
    return false;
  }

  if (isa<ClassTemplateSpecializationDecl, VarTemplateSpecializationDecl>(D))
    return false;

  return D->getCanonicalDecl() == D;
}

/// Filter non-reflectable members.
static Decl *findIterableMember(MetaActions &Meta, ASTContext &C, Decl *D,
                                bool Inclusive, SourceLocation Loc) {
  if (!D)
    return D;

  if (Inclusive) {
    if (isReflectableDecl(Meta, C, D, Loc))
      return D;

    // Handle the case where the first Decl is a LinkageSpecDecl.
    if (auto *LSDecl = dyn_cast_or_null<LinkageSpecDecl>(D)) {
      Decl *RecD =
          findIterableMember(Meta, C, *LSDecl->decls_begin(), true, Loc);
      if (RecD) return RecD;
    }
  }

  do {
    DeclContext *DC = D->getDeclContext();  // note: SemanticDC

    if (D->getLexicalDeclContext() == DC) {
      // Get the next declaration in the DeclContext.
      //
      // Explicit specializations of templates are created with the DeclContext
      // of the template from which they're instantiated, but they end up in the
      // DeclContext within which they're declared. We therefore skip over any
      // declarations whose DeclContext is different from the previous Decl;
      // otherwise, we may inadvertently break the chain of redeclarations in
      // difficult to predit ways.
      do {
        D = D->getNextDeclInContext();
      } while (D && D->getDeclContext() != DC);

      // In the case of namespaces, walk the redeclaration chain.
      if (auto *NSDecl = dyn_cast<NamespaceDecl>(DC)) {
        while (!D && NSDecl) {
          NSDecl = NSDecl->getPreviousDecl();
          D = NSDecl ? *NSDecl->decls_begin() : nullptr;
        }

        if (!D) {
          auto *Canonical = cast<NamespaceDecl>(DC->getPrimaryContext());
          D = Canonical->getLastMultDCSemaDecl();
        }
      }
    } else {
      D = D->getPrevMultDCDeclInSemaContext();
    }

    // We need to recursively descend into LinkageSpecDecls to iterate over the
    // members declared therein (e.g., `extern "C"` blocks).
    if (auto *LSDecl = dyn_cast_or_null<LinkageSpecDecl>(D)) {
      Decl *RecD =
          findIterableMember(Meta, C, *LSDecl->decls_begin(), true, Loc);
      if (RecD) return RecD;
    }

    // Pop back out of a recursively entered LinkageSpecDecl.
    if (!D && isa<LinkageSpecDecl>(DC))
      return findIterableMember(Meta, C, cast<Decl>(DC), false, Loc);
  } while (D && !isReflectableDecl(Meta, C, D, Loc));

  return D;
}

unsigned parentOf(APValue &Result, Decl *D) {
  if (!D)
    return diag::metafn_parent_of_undeclared;

  if (auto *FD = dyn_cast<FunctionDecl>(D); FD && FD->isExternC())
    return diag::metafn_parent_of_extern_c;
  else if (auto *VD = dyn_cast<VarDecl>(D); VD && VD->isExternC())
    return diag::metafn_parent_of_extern_c;

  auto *DC = D->getDeclContext();
  while (DC && !isa<NamespaceDecl>(DC) && !isa<RecordDecl>(DC) &&
               !isa<FunctionDecl>(DC) && !isa<TranslationUnitDecl>(DC) &&
               !isa<EnumDecl>(DC))
    DC = DC->getParent();

  assert(DC);
  if (auto *RD = dyn_cast<TagDecl>(DC))
    return SetAndSucceed(
        Result, makeReflection(RD->getASTContext().getCanonicalTagType(RD)));

  return SetAndSucceed(Result, makeReflection(cast<Decl>(DC)));
}

bool isSpecialMember(FunctionDecl *FD) {
  bool IsSpecial = false;
  if (const auto *MD = dyn_cast<CXXMethodDecl>(FD)) {
    IsSpecial = (isa<CXXDestructorDecl>(MD) || MD->isCopyAssignmentOperator() ||
                 MD->isMoveAssignmentOperator() ||
                 MD->getOverloadedOperator() == OO_Template); // P4340 ext

    if (auto *CtorD = dyn_cast<CXXConstructorDecl>(MD))
      IsSpecial = IsSpecial || (CtorD->isDefaultConstructor() ||
                                CtorD->isCopyConstructor() ||
                                CtorD->isMoveConstructor());
  }
  return IsSpecial;
}

static bool isFunctionOrMethodNoexcept(const QualType QT) {
  const Type* T = QT.getTypePtr();

  if (T->isFunctionProtoType()) {
    // This covers (virtual) methods & functions
    const auto *FPT = T->getAs<FunctionProtoType>();
    switch (FPT->getExceptionSpecType()) {
      case EST_BasicNoexcept:
      case EST_NoexceptTrue:
        return true;
      default:
        return false;
    }
  }

  return false;
}

static bool isConstQualifiedType(QualType QT) {
  bool result = QT.isConstQualified();
  if (auto *FPT = dyn_cast<FunctionProtoType>(QT))
    result |= FPT->isConst();

  return result;
}

static bool isVolatileQualifiedType(QualType QT) {
  bool result = QT.isVolatileQualified();
  if (auto *FPT = dyn_cast<FunctionProtoType>(QT))
    result |= FPT->isVolatile();

  return result;
}

QualType ComputeResultType(QualType ExprTy, const APValue &V) {
  SplitQualType SQT;

  if (V.isLValue() && !ExprTy->isPointerType() &&
      !V.getLValueBase().isNull()) {
    SQT = V.getLValueBase().getType().split();

    for (auto p = V.getLValuePath().begin();
         p != V.getLValuePath().end(); ++p) {
      const Decl *D = V.getLValuePath().back().getAsBaseOrMember().getPointer();
      if (D) {  // base or member case
        if (auto *VD = dyn_cast<FieldDecl>(D)) {
          QualType QT = VD->getType();
          SQT.Ty = QT.getTypePtr();

          if (QT.isConstQualified()) SQT.Quals.addConst();
          if (QT.isVolatileQualified()) SQT.Quals.addVolatile();

          continue;
        } else if (auto *TD = dyn_cast<CXXRecordDecl>(D)) {
          SQT.Ty = TD->getASTContext().getCanonicalTagType(TD).getTypePtr();
          continue;
        }

        llvm_unreachable("unknown lvalue path kind");
      } else { // array case
        QualType QT = cast<ArrayType>(SQT.Ty)->getElementType();
        SQT.Ty = QT.getTypePtr();
        if (QT.isConstQualified()) SQT.Quals.addConst();
        if (QT.isVolatileQualified()) SQT.Quals.addVolatile();
      }
    }
    return QualType(SQT.Ty, SQT.Quals.getAsOpaqueValue());
  }
  return desugarType(ExprTy, /*UnwrapAliases=*/true,
                     /*DropCV=*/!ExprTy->isRecordType(),
                     /*DropRefs=*/true);
}

static APValue MaybeUnproxy(ASTContext &C, APValue RV, bool Dealias = true) {
  assert(RV.isReflection());

  if (!RV.isReflectedEntityProxy())
    return RV;

  NamedDecl *ND = RV.getReflectedEntityProxy()->getTargetDecl();
  ND = cast<NamedDecl>(ND->getCanonicalDecl());

  if (auto *T = dyn_cast<TypeDecl>(ND)) {
    QualType QT = C.getTypeDeclType(T);
    if (Dealias)
      QT = desugarType(QT, /*UnwrapAlias=*/true, /*DropCV=*/false,
                       /*DropRefs=*/false);

    return APValue(ReflectionKind::Type, QT.getAsOpaquePtr());
  } else if (auto *T = dyn_cast<TemplateDecl>(ND)) {
    return APValue(ReflectionKind::Template, T);
  }

  return APValue(ReflectionKind::Declaration, ND);
}


// -----------------------------------------------------------------------------
// Diagnostic helper function
// -----------------------------------------------------------------------------

StringRef DescriptionOf(APValue RV, bool Granular = true) {
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
    return "a null reflection";
  case ReflectionKind::Type:
    if (isTypeAlias(RV.getReflectedType())) return "type alias";
    else return "a type";
  case ReflectionKind::Object:
    return "an object";
  case ReflectionKind::Value:
    return "a value";
  case ReflectionKind::Declaration: {
    ValueDecl *D = RV.getReflectedDecl();

    switch (D->getDeclName().getNameKind()) {
    case DeclarationName::CXXConstructorName:
      return "a constructor";
    case DeclarationName::CXXDestructorName:
      return "a destructor";
    case DeclarationName::CXXConversionFunctionName:
      return "a conversion function";
    case DeclarationName::CXXOperatorName:
      return "an operator function";
    case DeclarationName::CXXLiteralOperatorName:
      return "a literal operator";
    default:
      break;
    }
    if (auto *FD = dyn_cast<FieldDecl>(D)) {
      if (FD->isUnnamedBitField()) return "an unnamed bit-field";
      else if (FD->isBitField()) return "a bit-field";
      return "a non-static data member";
    }
    else if (isa<ParmVarDecl>(D)) return "function parameter";
    else if (isa<VarDecl>(D)) return "a variable";
    else if (isa<BindingDecl>(D)) return "a structured binding";
    else if (isa<FunctionDecl>(D)) return "a function";
    else if (isa<EnumConstantDecl>(D)) return "a enumerator";
    llvm_unreachable("unhandled declaration kind");
  }
  case ReflectionKind::Template: {
    TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();

    switch (TD->getDeclName().getNameKind()) {
    case DeclarationName::CXXConstructorName:
      return "a constructor template";
    case DeclarationName::CXXDestructorName:
      return "a destructor template";
    case DeclarationName::CXXConversionFunctionName:
      return "a conversion function template";
    case DeclarationName::CXXOperatorName:
      return "an operator function template";
    case DeclarationName::CXXLiteralOperatorName:
      return "a literal operator template";
    default:
      break;
    }
    if (isa<FunctionTemplateDecl>(TD)) return "a function template";
    else if (isa<ClassTemplateDecl>(TD)) return "a class template";
    else if (isa<TypeAliasTemplateDecl>(TD)) return "an alias template";
    else if (isa<VarTemplateDecl>(TD)) return "a variable template";
    else if (isa<ConceptDecl>(TD)) return "a concept";
    llvm_unreachable("unhandled template kind");
  }
  case ReflectionKind::Namespace: {
    Decl *D = RV.getReflectedNamespace();
    if (isa<TranslationUnitDecl>(D)) return "the global namespace";
    else if (isa<NamespaceAliasDecl>(D)) return "a namespace alias";
    else if (isa<NamespaceDecl>(D)) return "a namespace";
    llvm_unreachable("unhandled namespace kind");
  }
  case ReflectionKind::EntityProxy: {
    return "an entity proxy";
  }
  case ReflectionKind::BaseSpecifier: {
    return "a base class specifier";
  }
  case ReflectionKind::Parameter: {
    return "a parameter";
  }
  case ReflectionKind::DataMemberSpec: {
    return "a description of a non-static data member";
  }
  case ReflectionKind::DeclarationSpec: {
    return "a declaration description";
  }
  case ReflectionKind::Annotation: {
    return "an annotation";
  }
  case ReflectionKind::Expression: {
    return "an expression";
  }
  case ReflectionKind::OverloadSet: {
    return "an overload set";
  }
  }
  llvm_unreachable("unknown reflection kind");
}

// An overload set answers a query about a property its candidates share --
// their name, their scope -- as each of them would: this gives the first
// candidate if all of them agree on Key(candidate), and null otherwise.
template <typename KeyFn>
static NamedDecl *agreeingCandidate(const OverloadSetData *OS, KeyFn Key) {
  ArrayRef<NamedDecl *> Ds = OS->decls();
  for (NamedDecl *D : Ds.drop_front())
    if (Key(D) != Key(Ds.front()))
      return nullptr;
  return Ds.front();
}
static auto NameOfCandidate = [](NamedDecl *D) { return D->getDeclName(); };
static auto ScopeOfCandidate = [](NamedDecl *D) { return D->getDeclContext(); };

bool DiagnoseReflectionKind(DiagFn Diagnoser, SourceRange Range,
                            StringRef Expected, StringRef Instead = "") {
  if (!Instead.empty())
    Diagnoser(Range.getBegin(),
              diag::metafn_expected_reflection_of_but_got)
        << Expected << Instead << Range;
  else
    Diagnoser(Range.getBegin(), diag::metafn_expected_reflection_of)
        << Expected << Range;

  return true;
}

// -----------------------------------------------------------------------------
// Metafunction implementations
// -----------------------------------------------------------------------------

bool get_begin_enumerator_decl_of(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    Decl *D = findTypeDecl(RV.getReflectedType());

    if (auto enumDecl = dyn_cast_or_null<EnumDecl>(D)) {
      if (auto itr = enumDecl->enumerator_begin();
          itr != enumDecl->enumerator_end()) {
        return SetAndSucceed(Result, makeReflection(*itr));
      }
      return SetAndSucceed(Result, Sentinel);
    }
    return DiagnoseReflectionKind(Diagnoser, Range, "an enum type");
  }
  case ReflectionKind::Null:
  case ReflectionKind::Declaration:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  {
    return DiagnoseReflectionKind(Diagnoser, Range, "an enum type",
                                  DescriptionOf(RV));
  }
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_next_enumerator_decl_of(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Declaration: {
    Decl *currEnumConstDecl = RV.getReflectedDecl();
    if(auto nextEnumConstDecl = currEnumConstDecl->getNextDeclInContext()) {
      return SetAndSucceed(Result, makeReflection(nextEnumConstDecl));
    }
    return SetAndSucceed(Result, Sentinel);
  }
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  {
    llvm_unreachable("should have failed in 'get_begin_enumerator_decl_of'");
  }
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_ith_base_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  APValue Idx;
  if (!Evaluator(Idx, Args[2], true))
    return true;
  size_t idx = Idx.getInt().getExtValue();

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                     /*DropRefs=*/false);

    Decl *typeDecl = findTypeDecl(QT);

    if (auto cxxRecordDecl = dyn_cast_or_null<CXXRecordDecl>(typeDecl)) {
      // A class that is currently being defined is incomplete, but its bases
      // are already known (the base-clause precedes the member-specification),
      // so base introspection is allowed mid-definition. Don't (re-)instantiate
      // it in that case: it's already being instantiated, and instantiating its
      // member definitions requires the complete type. A type incomplete for
      // any other reason cannot be introspected.
      bool BeingDefined = cxxRecordDecl->isBeingDefined();
      if (!BeingDefined) {
        Meta.EnsureInstantiated(typeDecl, Range);
        if (RV.getReflectedType()->isIncompleteType())
          return Diagnoser(Range.getBegin(),
                           diag::metafn_cannot_introspect_type)
              << 0 << 0 << Range;
      }

      auto numBases = cxxRecordDecl->getNumBases();
      if (idx >= numBases)
        return SetAndSucceed(Result, Sentinel);

      // the unqualified base class
      CXXBaseSpecifier *baseClassItr = cxxRecordDecl->bases_begin() + idx;
      return SetAndSucceed(Result, makeReflection(baseClassItr));
    }
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
        << 0 << 1 << Range;
  }
  case ReflectionKind::Null:
  case ReflectionKind::Declaration:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a class type",
                                  DescriptionOf(RV));
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_ith_template_argument_of(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  APValue Idx;
  if (!Evaluator(Idx, Args[2], true))
    return true;
  size_t idx = Idx.getInt().getExtValue();

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    SmallVector<TemplateArgument, 4> TArgs;
    if (getTemplateArgumentsFromType(RV.getReflectedType(), TArgs))
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a template specialization");

    APValue R = getNthTemplateArgument(C, TArgs, Evaluator, Sentinel, idx);
    if (R.isReflectedDecl())
      R = APValue(APValue::LValueBase{R.getReflectedDecl()}, CharUnits::Zero(),
                  {}, false, false).Lift(QualType{});
    return SetAndSucceed(Result, R);
  }
  case ReflectionKind::Declaration: {
    SmallVector<TemplateArgument, 4> TArgs;
    if (getTemplateArgumentsFromDecl(RV.getReflectedDecl(), TArgs))
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a template specialization");
    APValue R = getNthTemplateArgument(C, TArgs, Evaluator, Sentinel, idx);
    if (R.isReflectedDecl() && !isa<FunctionDecl>(R.getReflectedDecl()))
      R = APValue(APValue::LValueBase{R.getReflectedDecl()}, CharUnits::Zero(),
                  {}, false, false).Lift(QualType{});
    return SetAndSucceed(Result, R);
  }
  case ReflectionKind::Null:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a template specialization",
                                  DescriptionOf(RV));
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_begin_member_decl_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  assert(Args[0]->getType()->isReflectionType());
  APValue RV;
  if (!Evaluator(RV, Args[0], true)) {
    return true;
  }

  assert(Args[1]->getType()->isReflectionType());
  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
  {
    QualType QT = RV.getReflectedType();
    if (isTypeAlias(QT))
      QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                       /*DropRefs=*/false);

    if (isa<EnumType>(QT)) {
      Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
            << 1 << 1 << Range;
      return Diagnoser(Range.getBegin(), diag::metafn_members_of_enum) << Range;
    }

    ensureDeclared(C, QT, Range.getBegin());
    Decl *typeDecl = findTypeDecl(QT);
    if (!typeDecl)
      return true;

    // A class that is currently being defined (e.g. when 'members_of' is called
    // from a consteval block within the class's member-specification) is
    // incomplete, but we still allow introspecting the members declared so far
    // so that members can be injected conditioned on the members already
    // present.
    bool BeingDefined = false;
    if (auto *TD = dyn_cast<TagDecl>(typeDecl); TD && TD->isBeingDefined())
      BeingDefined = true;

    if (!BeingDefined) {
      // Only complete the type when it is *not* already mid-definition.
      // Instantiating a class-template specialization (and its member
      // definitions) requires the complete type; doing so for a specialization
      // that is currently being instantiated would re-enter instantiation and
      // try to instantiate members whose signatures reference the still
      // incomplete type. A type that is incomplete for any other reason is
      // ill-formed here.
      if (!Meta.EnsureInstantiated(typeDecl, Range))
        return true;

      if (QT->isIncompleteType())
        return true;

      // Don't force-declare implicit special members while the class is still
      // being defined: whether they exist / are deleted depends on the complete
      // member-specification, which isn't available yet.
      if (auto *CXXRD = dyn_cast<CXXRecordDecl>(typeDecl))
        Meta.EnsureDeclarationOfImplicitMembers(CXXRD);
    }

    DeclContext *declContext = dyn_cast<DeclContext>(typeDecl);
    assert(declContext && "no DeclContext?");

    Decl* beginMember = findIterableMember(Meta, C, *declContext->decls_begin(),
                                           true, Range.getBegin());
    if (!beginMember)
      return SetAndSucceed(Result, Sentinel);
    return SetAndSucceed(Result,
                         APValue(ReflectionKind::Declaration, beginMember));
  }
  case ReflectionKind::Namespace: {
    Decl *NS = RV.getReflectedNamespace();
    if (auto *A = dyn_cast<NamespaceAliasDecl>(NS))
      NS = A->getNamespace();

    DeclContext *DC = cast<DeclContext>(NS->getMostRecentDecl());

    Decl *beginMember = findIterableMember(Meta, C, *DC->decls_begin(), true,
                                           Range.getBegin());
    if (!beginMember)
      return SetAndSucceed(Result, Sentinel);
    return SetAndSucceed(Result,
                         APValue(ReflectionKind::Declaration, beginMember));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Declaration:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return true;
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_next_member_decl_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  assert(Args[0]->getType()->isReflectionType());
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  assert(Args[1]->getType()->isReflectionType());

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  if (Decl *Next = findIterableMember(Meta, C, RV.getReflectedDecl(), false,
                                       Range.getBegin()))
    return SetAndSucceed(Result, APValue(ReflectionKind::Declaration, Next));
  return SetAndSucceed(Result, Sentinel);
}

bool is_structural_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  auto result = false;
  if (RV.isReflectedType()) {
    // If this is a declared type with a reachable definition, ensure that the
    // type is instantiated.
    if (Decl *typeDecl = findTypeDecl(RV.getReflectedType()))
      Meta.EnsureInstantiated(typeDecl, Range);

    const QualType QT = RV.getReflectedType();
    const Type* T = QT.getTypePtr();

    // An incomplete class type is not structural; 'isStructuralType' would
    // assert if asked about a class with no definition.
    if (const CXXRecordDecl *RD = T->getAsCXXRecordDecl();
        RD && !RD->hasDefinition())
      result = false;
    else
      result = T->isStructuralType();
  }

  return SetAndSucceed(Result, makeBool(C, result));
}

bool map_decl_to_entity(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  Decl *D = RV.getReflectedDecl();

  if (auto *TyDecl = dyn_cast<TypeDecl>(D)) {
    QualType QT = C.getTypeDeclType(TyDecl);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  return SetAndSucceed(Result, makeReflection(D));
}


// -----------------------------------------------------------------------------
// Expression macros
// -----------------------------------------------------------------------------

/// Strip the implicit conversions wrapped around an operand of a binary
/// operation, giving back the operand as written. Temporaries bound by a
/// CXXBindTemporaryExpr are kept: that node owns the destructor call.
static Expr *operandAsWritten(Expr *E) {
  while (true) {
    if (auto *ICE = dyn_cast<ImplicitCastExpr>(E))
      E = ICE->getSubExprAsWritten();
    else if (auto *MTE = dyn_cast<MaterializeTemporaryExpr>(E))
      E = MTE->getSubExpr();
    else if (auto *CE = dyn_cast<CXXConstructExpr>(E);
             CE && !isa<CXXTemporaryObjectExpr>(CE) && CE->getNumArgs() == 1 &&
             CE->getConstructor()->isCopyOrMoveConstructor())
      E = CE->getArg(0);
    else
      return E;
  }
}

/// If \p E applies a binary operator (built-in, overloaded, or rewritten),
/// report the operator and the operands as written.
static bool decomposeBinaryOperation(Expr *E, OverloadedOperatorKind &OO,
                                     Expr *&LHS, Expr *&RHS) {
  E = E->IgnoreParenImpCasts();
  if (auto *BO = dyn_cast<BinaryOperator>(E)) {
    OO = BinaryOperator::getOverloadedOperator(BO->getOpcode());
    LHS = BO->getLHS();
    RHS = BO->getRHS();
  } else if (auto *OC = dyn_cast<CXXOperatorCallExpr>(E)) {
    if (OC->getNumArgs() != 2 || !OC->isInfixBinaryOp())
      return false;
    OO = OC->getOperator();
    LHS = OC->getArg(0);
    RHS = OC->getArg(1);
  } else if (auto *RBO = dyn_cast<CXXRewrittenBinaryOperator>(E)) {
    CXXRewrittenBinaryOperator::DecomposedForm DF = RBO->getDecomposedForm();
    OO = BinaryOperator::getOverloadedOperator(DF.Opcode);
    LHS = const_cast<Expr *>(DF.LHS);
    RHS = const_cast<Expr *>(DF.RHS);
  } else {
    return false;
  }
  if (OO == OO_None)
    return false;
  LHS = operandAsWritten(LHS);
  RHS = operandAsWritten(RHS);
  return true;
}

bool source_text_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                    Decl *ContainingDecl) {
  assert(Args[1]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[1], true))
    return true;
  if (!RV.isReflectedExpression())
    return DiagnoseReflectionKind(Diagnoser, Range, "an expression",
                                  DescriptionOf(RV));

  const Expr *E = RV.getReflectedExpression();
  bool Invalid = false;
  StringRef Text = Lexer::getSourceText(
      CharSourceRange::getTokenRange(E->getSourceRange()),
      C.getSourceManager(), C.getLangOpts(), &Invalid);
  if (Invalid)
    Text = "";

  Expr *StrLit = makeStrLiteral(Text, C, /*Utf8=*/false);
  APValue::LValuePathEntry Path[1] = {APValue::LValuePathEntry::ArrayIndex(0)};
  return SetAndSucceed(Result,
                       APValue(StrLit, CharUnits::Zero(), Path, false));
}

bool is_binary_operation(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  OverloadedOperatorKind OO;
  Expr *LHS, *RHS;
  bool Is = RV.isReflectedExpression() &&
            decomposeBinaryOperation(RV.getReflectedExpression(), OO, LHS, RHS);
  return SetAndSucceed(Result, makeBool(C, Is));
}

bool get_ith_operand_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  APValue Idx;
  if (!Evaluator(Idx, Args[1], true))
    return true;

  OverloadedOperatorKind OO;
  Expr *LHS, *RHS;
  if (!RV.isReflectedExpression() ||
      !decomposeBinaryOperation(RV.getReflectedExpression(), OO, LHS, RHS))
    return DiagnoseReflectionKind(Diagnoser, Range, "a binary operation",
                                  DescriptionOf(RV));

  Expr *Operand = Idx.getInt().getZExtValue() == 0 ? LHS : RHS;
  return SetAndSucceed(Result, APValue(ReflectionKind::Expression, Operand));
}

bool token_count(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(ResultTy == C.getSizeType());

  APValue TS;
  if (!Evaluator(TS, Args[0], true))
    return true;
  if (!TS.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");

  return SetAndSucceed(Result, APValue(C.MakeIntValue(
                                   TS.getTokenSequence().size(),
                                   C.getSizeType())));
}

// Evaluate Args[0] as a token sequence; if it is exactly one token, put it in
// Tok (annotation tokens included). Returns false on evaluation failure.
static bool getSingleToken(EvalFn Evaluator, Expr *Arg,
                           std::optional<Token> &Tok) {
  APValue TS;
  if (!Evaluator(TS, Arg, true))
    return false;
  if (TS.isTokenSequence() && TS.getTokenSequence().size() == 1)
    Tok = TS.getTokenSequence()[0];
  return true;
}

/// identifier_of(token_sequence): the spelling of a single identifier token,
/// as a string literal of the requested character type (Args[0] is the
/// result type, Args[2] selects UTF-8), like identifier_of(info).
bool identifier_of_token(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                         QualType ResultTy, SourceRange Range,
                         ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  std::optional<Token> Tok;
  if (!getSingleToken(Evaluator, Args[1], Tok))
    return true;

  bool IsUtf8;
  {
    APValue Scratch;
    if (!Evaluator(Scratch, Args[2], true))
      return true;
    IsUtf8 = Scratch.getInt().getBoolValue();
  }

  if (!Tok || !Tok->is(tok::identifier))
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a single identifier token");

  Expr *StrLit =
      makeStrLiteral(Tok->getIdentifierInfo()->getName(), C, IsUtf8);
  APValue::LValuePathEntry Path[1] = {APValue::LValuePathEntry::ArrayIndex(0)};
  return SetAndSucceed(Result,
                       APValue(StrLit, CharUnits::Zero(), Path, false));
}

/// unique_id(prefix): the identifier 'prefix#N', which nothing written in
/// source or made by id() can spell, numbered per enclosing definition.
bool unique_id(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  std::optional<Token> Prefix;
  if (!getSingleToken(Evaluator, Args[0], Prefix))
    return true;
  if (!Prefix || !Prefix->is(tok::identifier))
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a single identifier token");

  SmallString<32> Name(Prefix->getIdentifierInfo()->getName());
  Name += '#';
  Name += llvm::utostr(Meta.NextUniqueNameOrdinal());
  IdentifierInfo &II = C.Idents.get(Name);

  Token Tok = *Prefix;
  Tok.setIdentifierInfo(&II);
  Tok.setLength(II.getLength());
  Token Toks[] = {Tok};
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

/// is_unique_id(token): whether the token is an identifier unique_id made.
/// Its name is 'prefix#N', which nothing else -- source, id(), tokenize() --
/// can produce: that spelling is this file's to know.
bool is_unique_id(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  assert(ResultTy == C.BoolTy);
  std::optional<Token> Tok;
  if (!getSingleToken(Evaluator, Args[0], Tok))
    return true;
  bool IsUnique = Tok && Tok->is(tok::identifier) &&
                  Tok->getIdentifierInfo()->getName().contains('#');
  return SetAndSucceed(Result, makeBool(C, IsUnique));
}

// Ordinals must match std::meta::token_kind in <meta>.
enum class MetaTokenKind : uint64_t {
  Identifier = 0,
  Keyword = 1,
  Literal = 2,
  Punctuator = 3,
  Annotation = 4,
  Unknown = 5,
};

bool token_kind_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  assert(ResultTy == C.getSizeType());
  std::optional<Token> Tok;
  if (!getSingleToken(Evaluator, Args[0], Tok))
    return true;
  MetaTokenKind K = MetaTokenKind::Unknown;
  if (Tok) {
    tok::TokenKind TK = Tok->getKind();
    if (Tok->isAnnotation())
      K = MetaTokenKind::Annotation;
    else if (TK == tok::identifier)
      K = MetaTokenKind::Identifier;
    else if (tok::getKeywordSpelling(TK))
      K = MetaTokenKind::Keyword;
    else if (tok::isLiteral(TK))
      K = MetaTokenKind::Literal;
    else if (tok::getPunctuatorSpelling(TK))
      K = MetaTokenKind::Punctuator;
  }
  return SetAndSucceed(
      Result, APValue(C.MakeIntValue(static_cast<uint64_t>(K),
                                     C.getSizeType())));
}

bool operator_of_token(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(ResultTy == C.getSizeType());
  std::optional<Token> Tok;
  if (!getSingleToken(Evaluator, Args[0], Tok))
    return true;
  OverloadedOperatorKind OO =
      Tok ? getOverloadedOperatorForTokenKind(Tok->getKind()) : OO_None;
  if (OO == OO_None)
    return DiagnoseReflectionKind(Diagnoser, Range, "a single operator token");
  return SetAndSucceed(
      Result, APValue(C.MakeIntValue(getMetaIndexForOverloadedOperator(OO),
                                     C.getSizeType())));
}

// EXPERIMENTAL (benchmarking a vector<token> model): concatenate the
// token_sequence elements of an array, given as (pointer, count), in one
// step -- standing in for the compiler consuming a vector<token> directly
// (interpolating it, or taking it as a macro's result).
bool tokens_join(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  APValue Count;
  if (!Evaluator(Count, Args[1], true))
    return true;
  uint64_t N = Count.getInt().getZExtValue();
  QualType ElemTy = Args[0]->getType()->getPointeeType().getUnqualifiedType();
  SmallVector<Token, 64> Toks;
  for (uint64_t K = 0; K < N; ++K) {
    llvm::APInt Idx(C.getTypeSize(C.getSizeType()), K, false);
    Expr *Elem = new (C) ArraySubscriptExpr(
        Args[0],
        IntegerLiteral::Create(C, Idx, C.getSizeType(), Args[1]->getExprLoc()),
        ElemTy, VK_LValue, OK_Ordinary, Range.getBegin());
    APValue V;
    if (!Evaluator(V, Elem, true) || !V.isTokenSequence())
      return true;
    TokenSequenceData TSD = V.getTokenSequence();
    Toks.append(TSD.begin(), TSD.end());
  }
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

// The tokens of a token array as an array of std::meta::token in static
// storage (an unnamed global constant of its own: tokens that compare equal
// may still differ, e.g. interpolated constants of different types, so it is
// not shared): a pointer to its first element, or null for an empty array.
// This is the storage a std::meta::token_sequence iterates over.
bool tokens_materialize(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue TS;
  if (!Evaluator(TS, Args[0], true) || !TS.isTokenSequence())
    return true;
  return SetAndSucceed(Result,
                       MaterializeTokens(C, TS.getTokenSequence(), ResultTy));
}

// EXPERIMENTAL: implemented natively by the constant evaluator (see
// Metafunction::getTokenArrayOp); never reached.
bool tokens_fill(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  return true;
}

// members_gather(info* dst, info r, size_t kind, info scope,
//                info designating_class, size_t capacity)
//
// The reflections that members_of (kind 0), bases_of (1),
// static_data_members_of (2), nonstatic_data_members_of (3), or subobjects_of
// (4: the bases, then the non-static data members) give for 'r' in the access
// context -- or (5) the hidden friends of 'r' (hidden_friends_of), for which
// the access context does not matter --
// context (scope, designating_class), as an array. The constant evaluator
// writes them to 'dst' (see Metafunction::isMemberGather); 'dst' and
// 'capacity' are not read here.
//
// Each step is the metafunction the library would call, called directly:
// the same walk (get_begin_member_decl_of / get_next_member_decl_of /
// map_decl_to_entity, or get_ith_base_of), the same access check (only class
// members, bases and enumerators are checked, by is_accessible), and the same
// kind predicates -- without the interpreted iterator, the intermediate
// vectors, and the call through the constant evaluator for each.
bool members_gather(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                    Decl *ContainingDecl) {
  APValue R, KindV, Scope, Designating;
  if (!Evaluator(R, Args[1], true) || !Evaluator(KindV, Args[2], true) ||
      !Evaluator(Scope, Args[3], true) ||
      !Evaluator(Designating, Args[4], true))
    return true;
  uint64_t Kind = KindV.getInt().getZExtValue();

  // A metafunction's arguments are expressions: wrap each value in one.
  auto ArgOf = [&](const APValue &V, QualType T) -> Expr * {
    auto *OVE = new (C) OpaqueValueExpr(Range.getBegin(), T, VK_PRValue);
    return ConstantExpr::Create(C, OVE, V);
  };
  auto Call = [&](decltype(&members_gather) Fn, QualType RT,
                  ArrayRef<Expr *> As, APValue &Out) {
    return Fn(Out, C, Meta, Evaluator, Diagnoser, AllowInjection, RT, Range, As,
              ContainingDecl);
  };
  auto IsTrue = [](const APValue &B) { return B.getInt().getBoolValue(); };

  APValue Sentinel = makeReflection(C.VoidTy);
  auto IsSentinel = [&](const APValue &V) {
    return V.isReflectedType() && C.hasSameType(V.getReflectedType(), C.VoidTy);
  };
  Expr *RE = ArgOf(R, C.MetaInfoTy);
  Expr *SentinelE = ArgOf(Sentinel, C.MetaInfoTy);
  Expr *ScopeE = ArgOf(Scope, C.MetaInfoTy);
  Expr *DesignatingE = ArgOf(Designating, C.MetaInfoTy);

  // is_accessible(m, ctx), as the library has it.
  auto Accessible = [&](const APValue &M, bool &Acc) {
    Expr *ME = ArgOf(M, C.MetaInfoTy);
    APValue B;
    bool Checked = false;
    for (auto *Pred : {&is_class_member, &is_base, &is_enumerator}) {
      if (Call(Pred, C.BoolTy, {ME}, B))
        return true;
      if (IsTrue(B)) {
        Checked = true;
        break;
      }
    }
    if (!Checked) {
      Acc = true;
      return false;
    }
    if (Call(is_accessible, C.BoolTy, {ME, ScopeE, DesignatingE}, B))
      return true;
    Acc = IsTrue(B);
    return false;
  };

  SmallVector<APValue, 16> Out;
  auto Bases = [&]() {
    for (uint64_t I = 0;; ++I) {
      APValue B;
      Expr *IdxE =
          ArgOf(APValue(C.MakeIntValue(I, C.getSizeType())), C.getSizeType());
      if (Call(get_ith_base_of, C.MetaInfoTy, {RE, SentinelE, IdxE}, B))
        return true;
      if (IsSentinel(B))
        return false;
      bool Acc;
      if (Accessible(B, Acc))
        return true;
      if (Acc)
        Out.push_back(B);
    }
  };
  // Members, kept if accessible and (when given) the predicate holds.
  auto Members = [&](decltype(&members_gather) Pred) {
    APValue Cur;
    if (Call(get_begin_member_decl_of, C.MetaInfoTy, {RE, SentinelE}, Cur))
      return true;
    while (!IsSentinel(Cur)) {
      Expr *CurE = ArgOf(Cur, C.MetaInfoTy);
      APValue M;
      if (Call(map_decl_to_entity, C.MetaInfoTy, {CurE}, M))
        return true;
      bool Acc;
      if (Accessible(M, Acc))
        return true;
      if (Acc && Pred) {
        APValue B;
        if (Call(Pred, C.BoolTy, {ArgOf(M, C.MetaInfoTy)}, B))
          return true;
        Acc = IsTrue(B);
      }
      if (Acc)
        Out.push_back(M);
      APValue Next;
      if (Call(get_next_member_decl_of, C.MetaInfoTy, {CurE, SentinelE}, Next))
        return true;
      Cur = Next;
    }
    return false;
  };

  // The class's hidden friends: the functions and function templates first
  // declared by a friend declaration in it, in declaration order. They are
  // not members, so access does not apply.
  auto HiddenFriends = [&]() {
    if (!R.isReflectedType())
      return DiagnoseReflectionKind(Diagnoser, Range, "a class type",
                                    DescriptionOf(R));
    QualType QT = R.getReflectedType();
    if (isTypeAlias(QT))
      QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                       /*DropRefs=*/false);
    ensureDeclared(C, QT, Range.getBegin());
    auto *RD = dyn_cast_or_null<CXXRecordDecl>(findTypeDecl(QT));
    if (!RD)
      return DiagnoseReflectionKind(Diagnoser, Range, "a class type",
                                    DescriptionOf(R));
    // As for members_of: a class being defined shows what it has declared so
    // far; any other class is completed (instantiated) first.
    if (!RD->isBeingDefined()) {
      if (!Meta.EnsureInstantiated(RD, Range))
        return true;
      if (QT->isIncompleteType())
        return DiagnoseReflectionKind(Diagnoser, Range, "a complete class type",
                                      DescriptionOf(R));
    }
    if (CXXRecordDecl *Def = RD->getDefinition())
      RD = Def;
    for (Decl *D : RD->decls()) {
      auto *FrD = dyn_cast<FriendDecl>(D);
      if (!FrD)
        continue;
      NamedDecl *ND = FrD->getFriendDecl();
      if (!ND || !isa<FunctionDecl, FunctionTemplateDecl>(ND) ||
          ND->getCanonicalDecl() != ND)
        continue;
      // As for members_of: deduce a placeholder return type (instantiating
      // the definition if need be), and skip the function if it can't be
      // (unless its definition is just not yet processed).
      if (auto *FD = dyn_cast<FunctionDecl>(ND);
          FD && !Meta.EnsureDeducedReturnType(FD, Range.getBegin()) &&
          !hasPendingDefinition(FD))
        continue;
      Out.push_back(makeReflection(ND));
    }
    return false;
  };

  // The candidates of an overload set, in declaration order; a function or
  // function template is its own only candidate.
  auto Overloads = [&]() {
    APValue RU = MaybeUnproxy(C, R);
    if (RU.isReflectedOverloadSet()) {
      for (NamedDecl *D : RU.getReflectedOverloadSet()->decls())
        Out.push_back(makeReflection(D));
      return false;
    }
    if ((RU.isReflectedDecl() && isa<FunctionDecl>(RU.getReflectedDecl())) ||
        (RU.isReflectedTemplate() &&
         isa_and_nonnull<FunctionTemplateDecl>(
             RU.getReflectedTemplate().getAsTemplateDecl()))) {
      Out.push_back(RU);
      return false;
    }
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a function, function template, or overload "
                                  "set",
                                  DescriptionOf(RU));
  };

  auto Parameters = [&]() {
    for (uint64_t I = 0;; ++I) {
      APValue P;
      Expr *IdxE =
          ArgOf(APValue(C.MakeIntValue(I, C.getSizeType())), C.getSizeType());
      if (Call(get_ith_parameter_of, C.MetaInfoTy, {RE, SentinelE, IdxE}, P))
        return true;
      if (IsSentinel(P))
        return false;
      Out.push_back(P);
    }
  };

  bool Failed = false;
  switch (Kind) {
  case 0:
    Failed = Members(nullptr);
    break;
  case 1:
    Failed = Bases();
    break;
  case 2:
    Failed = Members(&is_variable);
    break;
  case 3:
    Failed = Members(&is_nonstatic_data_member);
    break;
  case 4:
    Failed = Bases() || Members(&is_nonstatic_data_member);
    break;
  case 5:
    Failed = HiddenFriends();
    break;
  case 6:
    Failed = Overloads();
    break;
  case 7:
    Failed = Parameters();
    break;
  default:
    llvm_unreachable("unknown member query");
  }
  if (Failed)
    return true;

  APValue Arr(APValue::UninitArray(), Out.size(), Out.size());
  for (unsigned I = 0; I != Out.size(); ++I)
    Arr.getArrayInitializedElt(I) = Out[I];
  return SetAndSucceed(Result, Arr);
}

// Native type transformations (remove_const, add_const, remove_reference,
// add_lvalue_reference, etc.) without instantiating <type_traits> templates.
bool transform_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                    Decl *ContainingDecl) {
  APValue R, KindV;
  if (!Evaluator(R, Args[0], true) || !Evaluator(KindV, Args[1], true))
    return true;
  if (!R.isReflectedType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a type", DescriptionOf(R));

  QualType QT = C.getCanonicalType(R.getReflectedType());
  auto IsRefableFunc = [](QualType T) {
    if (const auto *FPT = T->getAs<FunctionProtoType>())
      return FPT->getMethodQuals().empty() && FPT->getRefQualifier() == RQ_None;
    return true;
  };
  uint64_t Kind = KindV.getInt().getZExtValue();
  switch (Kind) {
  case 0: // remove_const
    if (!QT->isReferenceType())
      QT.removeLocalConst();
    break;
  case 1: // remove_volatile
    if (!QT->isReferenceType())
      QT.removeLocalVolatile();
    break;
  case 2: // remove_cv
    if (!QT->isReferenceType()) {
      QT.removeLocalConst();
      QT.removeLocalVolatile();
    }
    break;
  case 3: // add_const
    if (!QT->isReferenceType() && !QT->isFunctionType())
      QT.addConst();
    break;
  case 4: // add_volatile
    if (!QT->isReferenceType() && !QT->isFunctionType())
      QT.addVolatile();
    break;
  case 5: // add_cv
    if (!QT->isReferenceType() && !QT->isFunctionType()) {
      QT.addConst();
      QT.addVolatile();
    }
    break;
  case 6: // remove_reference
    QT = QT.getNonReferenceType();
    break;
  case 7: // add_lvalue_reference
    if (!QT->isVoidType() && IsRefableFunc(QT))
      QT = C.getLValueReferenceType(QT);
    break;
  case 8: // add_rvalue_reference
    if (!QT->isVoidType() && IsRefableFunc(QT)) {
      if (!QT->isLValueReferenceType())
        QT = C.getRValueReferenceType(QT.getNonReferenceType());
    }
    break;
  case 9: // remove_cvref
    QT = QT.getNonReferenceType();
    QT.removeLocalConst();
    QT.removeLocalVolatile();
    break;
  case 10: // remove_pointer
    if (QT->isPointerType())
      QT = QT->getPointeeType();
    break;
  case 11: // add_pointer
    if (QT->isVoidType() || IsRefableFunc(QT))
      QT = C.getPointerType(QT.getNonReferenceType());
    break;
  case 12: // the type itself (whatever it was named by)
    break;
  default:
    llvm_unreachable("unknown transform_type kind");
  }
  return SetAndSucceed(Result, makeReflection(QT));
}

bool display_string_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue R, IsUtf8V;
  if (!Evaluator(R, Args[1], true) || !Evaluator(IsUtf8V, Args[2], true))
    return true;
  bool IsUtf8 = IsUtf8V.getInt().getBoolValue();

  R = MaybeUnproxy(C, R);
  std::string Out;
  llvm::raw_string_ostream OS(Out);
  PrintingPolicy Policy(C.getLangOpts());
  Policy.SuppressTagKeyword = true;
  Policy.Bool = true;

  switch (R.getReflectionKind()) {
  case ReflectionKind::Null:
    Out = "(null-reflection)";
    break;
  case ReflectionKind::Namespace: {
    const Decl *D = R.getReflectedNamespace();
    if (isa<TranslationUnitDecl>(D))
      Out = "(global-namespace)";
    else if (const auto *NS = dyn_cast<NamespaceDecl>(D))
      Out = NS->isAnonymousNamespace() ? "(anonymous-namespace)"
                                       : NS->getNameAsString();
    else if (const auto *NAD = dyn_cast<NamespaceAliasDecl>(D))
      Out = NAD->getNameAsString();
    break;
  }
  case ReflectionKind::Type: {
    QualType QT = R.getReflectedType();
    if (const auto *RD = QT->getAsCXXRecordDecl();
        RD && (RD->isLambda() || RD->isAnonymousStructOrUnion())) {
      Out = "(anonymous type)";
    } else if (isTypeAlias(QT)) {
      if (const auto *TD = dyn_cast<TypedefType>(QT.getTypePtr())) {
        if (const auto *TAD = dyn_cast<TypeAliasDecl>(TD->getDecl())) {
          if (auto *Spec = TAD->getDescribedAliasTemplate()) {
            Out = Spec->getNameAsString();
          } else {
            QT.print(OS, Policy);
          }
        } else {
          QT.print(OS, Policy);
        }
      } else {
        QT.print(OS, Policy);
      }
    } else {
      QT.print(OS, Policy);
    }
    break;
  }
  case ReflectionKind::Template: {
    TemplateName TN = R.getReflectedTemplate();
    if (const auto *TD = TN.getAsTemplateDecl()) {
      if (const auto *FTD = dyn_cast<FunctionTemplateDecl>(TD)) {
        if (FTD->getTemplatedDecl()->isOverloadedOperator()) {
          Out = "operator template";
          break;
        }
      }
      TD->printName(OS, Policy);
    } else {
      TN.print(OS, Policy);
    }
    break;
  }
  case ReflectionKind::Declaration: {
    const ValueDecl *VD = R.getReflectedDecl();
    if (const auto *FD = dyn_cast<FunctionDecl>(VD)) {
      if (FD->getDeclName().getNameKind() ==
          DeclarationName::CXXLiteralOperatorName) {
        OS << "operator\"\""
           << FD->getDeclName().getCXXLiteralIdentifier()->getName();
      } else {
        FD->printName(OS, Policy);
      }
    } else {
      VD->printName(OS, Policy);
    }
    break;
  }
  case ReflectionKind::Parameter:
    R.getReflectedParameter()->printName(OS, Policy);
    break;
  case ReflectionKind::BaseSpecifier:
    R.getReflectedBaseSpecifier()->getType().print(OS, Policy);
    break;
  case ReflectionKind::Value:
    R.getReflectedValue().printPretty(OS, Policy,
                                      R.getTypeOfReflectedResult(C), &C);
    break;
  case ReflectionKind::Object:
    R.getReflectedObject().printPretty(OS, Policy,
                                       R.getTypeOfReflectedResult(C), &C);
    break;
  default:
    Out = "(reflection)";
    break;
  }

  Expr *StrLit = makeStrLiteral(Out, C, IsUtf8);
  APValue::LValuePathEntry Path[1] = {APValue::LValuePathEntry::ArrayIndex(0)};
  return SetAndSucceed(Result,
                       APValue(StrLit, CharUnits::Zero(), Path, false));
}

bool is_convertible_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  APValue FromV, ToV, NothrowV;
  if (!Evaluator(FromV, Args[0], true) || !Evaluator(ToV, Args[1], true) ||
      !Evaluator(NothrowV, Args[2], true))
    return true;
  if (!FromV.isReflectedType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a type",
                                  DescriptionOf(FromV));
  if (!ToV.isReflectedType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a type",
                                  DescriptionOf(ToV));
  bool Res = Meta.IsConvertibleType(
      FromV.getReflectedType(), ToV.getReflectedType(),
      NothrowV.getInt().getBoolValue(), Range.getBegin());
  return SetAndSucceed(Result, makeBool(C, Res));
}

// tokens_append(token array, token array or token): the first followed by
// the second (see AppendTokenSequenceData).
bool tokens_append(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  APValue L, R;
  if (!Evaluator(L, Args[0], true) || !Evaluator(R, Args[1], true))
    return true;
  if (!L.isTokenSequence() || !R.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");
  return SetAndSucceed(Result,
                       APValue(AppendTokenSequenceData(C, L.getTokenSequence(),
                                                       R.getTokenSequence())));
}

// tokens_subseq(token array, pos, n): the 'n' tokens (or as many as there
// are) starting at 'pos', viewing the same storage.
bool tokens_subseq(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  APValue TS, PosV, NV;
  if (!Evaluator(TS, Args[0], true) || !Evaluator(PosV, Args[1], true) ||
      !Evaluator(NV, Args[2], true))
    return true;
  if (!TS.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");
  TokenSequenceData TSD = TS.getTokenSequence();
  uint64_t Pos = PosV.getInt().getZExtValue();
  if (Pos > TSD.size())
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a position within the token sequence");
  uint64_t N = std::min<uint64_t>(NV.getInt().getZExtValue(), TSD.size() - Pos);
  return SetAndSucceed(
      Result, APValue(TokenSequenceData(N ? TSD.data() + Pos : nullptr, N)));
}

// tokens_equal(tokens, tokens): token by token (a token is one token).
bool tokens_equal(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  APValue A, B;
  if (!Evaluator(A, Args[0], true) || !Evaluator(B, Args[1], true))
    return true;
  if (!A.isTokenSequence() || !B.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");
  llvm::FoldingSetNodeID AID, BID;
  A.Profile(AID);
  B.Profile(BID);
  return SetAndSucceed(Result, makeBool(C, AID == BID));
}

// Whether two tokens are the same token, as tokens_equal compares them.
static bool sameToken(const Token &A, const Token &B) {
  if (A.getKind() != B.getKind())
    return false;
  if (A.isAnnotation()) {
    llvm::FoldingSetNodeID AID, BID;
    APValue(TokenSequenceData(&A, 1)).Profile(AID);
    APValue(TokenSequenceData(&B, 1)).Profile(BID);
    return AID == BID;
  }
  if (const IdentifierInfo *II = A.getIdentifierInfo())
    return B.getIdentifierInfo() &&
           II->getName() == B.getIdentifierInfo()->getName();
  if (A.isLiteral() && A.getLiteralData() && B.getLiteralData())
    return StringRef(A.getLiteralData(), A.getLength()) ==
           StringRef(B.getLiteralData(), B.getLength());
  return true;
}

// tokens_find(tokens, needle, pos, mode): the position of the first occurrence
// of 'needle' -- a token sequence (a token is one token) or a punctuator -- at
// or after 'pos', or npos.
//   mode == 0: unbalanced search.
//   mode == 1: balanced outside (), [], {}, [: :] opened at or after 'pos';
//              an unmatched closer ends the search.
//   mode == 2: balanced as mode == 1, plus '<', '>', and '>>' (outside any
//              non-angle brackets, so '(1 > 0)' does not close '<').
bool tokens_find(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(ResultTy == C.getSizeType());
  APValue Haystack, Needle, PosV, ModeV;
  if (!Evaluator(Haystack, Args[0], true) ||
      !Evaluator(Needle, Args[1], true) || !Evaluator(PosV, Args[2], true) ||
      !Evaluator(ModeV, Args[3], true))
    return true;
  if (!Haystack.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");
  TokenSequenceData Toks = Haystack.getTokenSequence();
  uint64_t Pos = PosV.getInt().getZExtValue();
  uint64_t Mode = ModeV.getInt().getZExtValue();
  bool Balanced = Mode != 0;
  bool Angles = Mode == 2;

  // The needle: a single token kind (a punctuator, or a one-token sequence
  // that is one), a single token, or a sequence.
  std::optional<tok::TokenKind> Kind;
  ArrayRef<Token> Seq;
  if (Needle.isInt()) {
    tok::TokenKind K =
        getPunctuatorForMetaIndex(Needle.getInt().getZExtValue());
    if (K == tok::unknown)
      return DiagnoseReflectionKind(Diagnoser, Range, "a punctuator");
    Kind = K;
  } else if (Needle.isTokenSequence()) {
    Seq = Needle.getTokenSequence();
    if (Seq.size() == 1 && getMetaIndexForPunctuator(Seq[0].getKind()) != ~0u)
      Kind = Seq[0].getKind();
  } else {
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a token, token sequence, or punctuator");
  }

  auto Found = [&](uint64_t I) {
    return SetAndSucceed(Result, APValue(C.MakeIntValue(I, C.getSizeType())));
  };
  uint64_t NPos = ~uint64_t(0);
  if (Pos > Toks.size())
    return Found(NPos);
  if (!Kind && Seq.empty())
    return Found(Pos);

  auto MatchesAt = [&](uint64_t I) {
    if (Kind)
      return Toks[I].is(*Kind);
    if (Seq.size() > Toks.size() - I)
      return false;
    for (uint64_t J = 0; J != Seq.size(); ++J)
      if (!sameToken(Toks[I + J], Seq[J]))
        return false;
    return true;
  };

  SmallVector<tok::TokenKind, 16> Stack;
  for (uint64_t I = Pos; I != Toks.size(); ++I) {
    if (Stack.empty() && MatchesAt(I))
      return Found(I);
    if (!Balanced)
      continue;
    tok::TokenKind TK = Toks[I].getKind();
    switch (TK) {
    case tok::l_paren:
    case tok::l_square:
    case tok::l_brace:
    case tok::l_splice:
      Stack.push_back(TK);
      break;
    case tok::r_paren:
    case tok::r_square:
    case tok::r_brace:
    case tok::r_splice:
      while (!Stack.empty() && Stack.back() == tok::less)
        Stack.pop_back();
      if (Stack.empty())
        return Found(NPos);
      Stack.pop_back();
      break;
    case tok::less:
      if (Angles && (Stack.empty() || Stack.back() == tok::less))
        Stack.push_back(tok::less);
      break;
    case tok::greater:
      if (Angles) {
        if (Stack.empty())
          return Found(NPos);
        if (Stack.back() == tok::less)
          Stack.pop_back();
      }
      break;
    case tok::greatergreater:
      if (Angles) {
        for (int Cnt = 0; Cnt < 2; ++Cnt) {
          if (Stack.empty())
            return Found(NPos);
          if (Stack.back() == tok::less)
            Stack.pop_back();
          else
            break;
        }
      }
      break;
    default:
      break;
    }
  }
  return Found(NPos);
}

// token_type(): only its type matters (<meta> defines std::meta::token as
// decltype of it); there is no value.
bool token_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  return DiagnoseReflectionKind(Diagnoser, Range, "an unevaluated operand");
}

bool punctuator_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  assert(ResultTy == C.getSizeType());
  std::optional<Token> Tok;
  if (!getSingleToken(Evaluator, Args[0], Tok))
    return true;
  unsigned Index = Tok ? getMetaIndexForPunctuator(Tok->getKind()) : ~0u;
  if (Index == ~0u)
    return DiagnoseReflectionKind(Diagnoser, Range, "a single punctuator token");
  return SetAndSucceed(Result,
                       APValue(C.MakeIntValue(Index, C.getSizeType())));
}

bool get_ith_token(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  APValue TS;
  if (!Evaluator(TS, Args[0], true))
    return true;
  APValue Idx;
  if (!Evaluator(Idx, Args[1], true))
    return true;
  if (!TS.isTokenSequence())
    return DiagnoseReflectionKind(Diagnoser, Range, "a token sequence");

  TokenSequenceData TSD = TS.getTokenSequence();
  uint64_t I = Idx.getInt().getZExtValue();
  if (I >= TSD.size())
    return DiagnoseReflectionKind(Diagnoser, Range, "a valid token index");

  Token Toks[] = {*(TSD.begin() + I)};
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool identifier_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[1], true))
    return true;

  bool IsUtf8;
  {
    APValue Scratch;
    if (!Evaluator(Scratch, Args[2], true))
      return true;
    IsUtf8 = Scratch.getInt().getBoolValue();
  }

  bool EnforceConsistent;
  {
    APValue Scratch;
    if (!Evaluator(Scratch, Args[3], true))
      return true;
    EnforceConsistent = Scratch.getInt().getBoolValue();
  }

  RV = MaybeUnproxy(C, RV, /*Dealias=*/false);
  if (RV.isReflectedOverloadSet())
    if (NamedDecl *ND =
            agreeingCandidate(RV.getReflectedOverloadSet(), NameOfCandidate))
      RV = makeReflection(ND);

  std::string Name;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    if (isTemplateSpecialization(QT))
      return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
          << 0 << Range;

    if (auto *D = findTypeDecl(QT))
      if (auto *ND = dyn_cast<NamedDecl>(D); ND && ND->getIdentifier())
        Name = ND->getIdentifier()->getName();

    break;
  }
  case ReflectionKind::Declaration: {
    if (auto *ND = dyn_cast<NamedDecl>(RV.getReflectedDecl())) {
      if (!findTemplateOfDecl(ND).isNull())
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 0 << Range;
      else if (isa<CXXConstructorDecl>(ND))
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 1 << Range;
      else if (isa<CXXDestructorDecl>(ND))
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 2 << Range;
      else if (ND->getDeclName().getNameKind() ==
               DeclarationName::CXXOperatorName)
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 3 << Range;
      else if (ND->getDeclName().getNameKind() ==
               DeclarationName::CXXConversionFunctionName)
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 4 << Range;

      if (auto *II = ND->getIdentifier())
        Name = II->getName();
      else if (auto *II = ND->getDeclName().getCXXLiteralIdentifier())
        Name = II->getName();
    }

    break;
  }
  case ReflectionKind::Parameter: {
    bool ConsistentName = getParameterName(RV.getReflectedParameter(), Name);
    if (EnforceConsistent && !ConsistentName) {
      return Diagnoser(Range.getBegin(), diag::metafn_inconsistent_name)
          << DescriptionOf(RV) << Range;
    }
    break;
  }
  case ReflectionKind::Template: {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD)) {
      if (isa<CXXConstructorDecl>(FTD->getTemplatedDecl()))
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 5 << Range;
      else if (FTD->getDeclName().getNameKind() ==
               DeclarationName::CXXOperatorName)
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 6 << Range;
      else if (FTD->getDeclName().getNameKind() ==
               DeclarationName::CXXConversionFunctionName)
        return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
            << 7 << Range;
    }


    if (auto *II = TD->getIdentifier())
      Name = II->getName();
    else if (auto *II = TD->getDeclName().getCXXLiteralIdentifier())
      Name = II->getName();

    break;
  }
  case ReflectionKind::Namespace: {
    if (isa<TranslationUnitDecl>(RV.getReflectedNamespace()))
      return Diagnoser(Range.getBegin(),
                       diag::metafn_name_of_unnamed_singleton) << 1 << Range;
    getDeclName(Name, C, RV.getReflectedNamespace());
    break;
  }
  case ReflectionKind::DataMemberSpec: {
    TagDataMemberSpec *TDMS = RV.getReflectedDataMemberSpec();
    if (TDMS->Name)
      Name = *TDMS->Name;
    break;
  }
  case ReflectionKind::DeclarationSpec: {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    if (FDS->Name)
      Name = *FDS->Name;
    else if (FDS->NameOperator != OO_None)
      return Diagnoser(Range.getBegin(), diag::metafn_name_is_not_identifier)
             << 3 << Range;
    else if (IdentifierInfo *II = FDS->Source->getIdentifier())
      Name = II->getName();
    break;
  }
  case ReflectionKind::BaseSpecifier: {
    CXXBaseSpecifier *Base = RV.getReflectedBaseSpecifier();
    QualType QT = Base->getType();
    if (!QT.isNull() && QT.getBaseTypeIdentifier()) {
      Name = QT.getBaseTypeIdentifier()->getName();
    }
    break;
  }
  case ReflectionKind::Null:
    return Diagnoser(Range.getBegin(),
                     diag::metafn_name_of_unnamed_singleton) << 0 << Range;
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::Expression:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_have_name)
        << DescriptionOf(RV) << Range;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  if (Name.empty())
    return Diagnoser(Range.getBegin(), diag::metafn_anonymous_entity)
        << DescriptionOf(RV) << Range;

  Expr *StrLit = makeStrLiteral(Name, C, IsUtf8);

  APValue::LValuePathEntry Path[1] = {APValue::LValuePathEntry::ArrayIndex(0)};
  return SetAndSucceed(Result,
                       APValue(StrLit, CharUnits::Zero(), Path, false));
}

bool has_identifier(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  RV = MaybeUnproxy(C, RV, /*Dealias=*/false);
  if (RV.isReflectedOverloadSet())
    if (NamedDecl *ND =
            agreeingCandidate(RV.getReflectedOverloadSet(), NameOfCandidate))
      RV = makeReflection(ND);

  bool HasIdentifier = false;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    if (isTemplateSpecialization(QT))
      break;

    if (auto *D = findTypeDecl(QT))
      if (auto *ND = dyn_cast<NamedDecl>(D); ND && ND->getIdentifier())
        HasIdentifier = (ND->getIdentifier() != nullptr);

    break;
  }
  case ReflectionKind::Parameter: {
    auto *PVD = RV.getReflectedParameter();

    std::string Name;
    bool Consistent = getParameterName(PVD, Name);

    HasIdentifier = Consistent && !Name.empty();
    break;
  }
  case ReflectionKind::Declaration: {
    auto *D = RV.getReflectedDecl();

    if (auto *FD = dyn_cast<FunctionDecl>(D);
               FD && FD->getTemplateSpecializationArgs())
      break;
    else if (isa<VarTemplateSpecializationDecl>(D))
      break;
    else if (auto *PVD = dyn_cast<ParmVarDecl>(D)) {
      std::string Name;
      (void) getParameterName(PVD, Name);
      HasIdentifier = !Name.empty();
    }
    else if (auto *ND = dyn_cast<NamedDecl>(D))
      HasIdentifier = (ND->getIdentifier() != nullptr);

    break;
  }
  case ReflectionKind::Template: {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      if (isa<CXXConstructorDecl>(FTD->getTemplatedDecl()))
        break;

    HasIdentifier = (TD->getIdentifier() != nullptr);
    break;
  }
  case ReflectionKind::Namespace: {
    if (auto *ND = dyn_cast<NamedDecl>(RV.getReflectedNamespace()))
      HasIdentifier = (ND->getIdentifier() != nullptr);
    break;
  }
  case ReflectionKind::DataMemberSpec: {
    TagDataMemberSpec *TDMS = RV.getReflectedDataMemberSpec();
    HasIdentifier = TDMS->Name && !TDMS->Name->empty();
    break;
  }
  case ReflectionKind::DeclarationSpec: {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    HasIdentifier = FDS->Name ? !FDS->Name->empty()
                    : FDS->NameOperator != OO_None
                        ? false
                        : FDS->Source->getIdentifier() != nullptr;
    break;
  }
  case ReflectionKind::Null:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    break;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }

  return SetAndSucceed(Result, makeBool(C, HasIdentifier));
}

bool operator_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.getSizeType());

  auto findOperatorOf = [](FunctionDecl *FD) -> size_t {
    return getMetaIndexForOverloadedOperator(FD->getOverloadedOperator());
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  RV = MaybeUnproxy(C, RV);

  size_t OperatorId = 0;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      OperatorId = findOperatorOf(FTD->getTemplatedDecl());
  } else if (RV.isReflectedDecl()) {
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      OperatorId = findOperatorOf(FD);
  } else if (RV.isReflectedFunctionDeclSpec()) {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    if (FDS->NameOperator != OO_None)
      OperatorId = getMetaIndexForOverloadedOperator(FDS->NameOperator);
    else if (FunctionDecl *FD = FDS->Source->getAsFunction())
      OperatorId = findOperatorOf(FD);
  } else if (RV.isReflectedExpression()) {
    OverloadedOperatorKind OO;
    Expr *LHS, *RHS;
    if (decomposeBinaryOperation(RV.getReflectedExpression(), OO, LHS, RHS))
      OperatorId = getMetaIndexForOverloadedOperator(OO);
  }

  if (OperatorId == 0)
    return Diagnoser(Range.getBegin(), diag::metafn_not_an_operator)
        << DescriptionOf(RV) << Range;

  return SetAndSucceed(Result,
                       APValue(C.MakeIntValue(OperatorId, C.getSizeType())));
}

// Ordinals must match std::meta::operator_form in <meta>.
enum class MetaOperatorForm : uint64_t { Prefix = 0, Postfix = 1, Binary = 2 };

// operator_form_of(r): the form of expression the operator function (or
// operator function template) r implements -- prefix (@x), postfix (x@,
// including x(...), x[...], and x->), or binary (x @ y) -- as determined by
// the operator and its number of operands, counting an implicit object
// parameter. (Postfix ++ and -- take a second, dummy int operand.) The same
// domain as operator_of, except allocation and deallocation functions and
// 'operator template', which implement no operator expression.
bool operator_form_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.getSizeType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  RV = MaybeUnproxy(C, RV);

  auto Form = [&](MetaOperatorForm F) {
    return SetAndSucceed(Result,
                         APValue(C.MakeIntValue(uint64_t(F), C.getSizeType())));
  };

  // A binary expression (as operator_of takes, e.g. a macro's operand).
  if (RV.isReflectedExpression()) {
    OverloadedOperatorKind OO;
    Expr *LHS, *RHS;
    if (decomposeBinaryOperation(RV.getReflectedExpression(), OO, LHS, RHS))
      return Form(MetaOperatorForm::Binary);
    return Diagnoser(Range.getBegin(), diag::metafn_not_an_operator)
           << DescriptionOf(RV) << Range;
  }

  FunctionDecl *FD = nullptr;
  if (RV.isReflectedTemplate()) {
    if (auto *FTD = dyn_cast_or_null<FunctionTemplateDecl>(
            RV.getReflectedTemplate().getAsTemplateDecl()))
      FD = FTD->getTemplatedDecl();
  } else if (RV.isReflectedDecl()) {
    FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl());
  }
  OverloadedOperatorKind OO = FD ? FD->getOverloadedOperator() : OO_None;
  if (OO == OO_None)
    return Diagnoser(Range.getBegin(), diag::metafn_not_an_operator)
           << DescriptionOf(RV) << Range;

  switch (OO) {
  case OO_New:
  case OO_Delete:
  case OO_Array_New:
  case OO_Array_Delete:
  case OO_Template:
    return DiagnoseReflectionKind(
        Diagnoser, Range,
        "an operator function that implements an operator expression",
        DescriptionOf(RV));
  case OO_Call:
  case OO_Subscript:
  case OO_Arrow:
    return Form(MetaOperatorForm::Postfix);
  case OO_Tilde:
  case OO_Exclaim:
  case OO_Coawait:
    return Form(MetaOperatorForm::Prefix);
  default:
    break;
  }

  // The rest depend on the number of operands. (A pack has none yet.)
  if (llvm::any_of(FD->parameters(),
                   [](ParmVarDecl *P) { return P->isParameterPack(); }))
    return DiagnoseReflectionKind(
        Diagnoser, Range,
        "an operator function template without a function parameter pack",
        DescriptionOf(RV));
  unsigned Operands = FD->getNumParams();
  if (auto *MD = dyn_cast<CXXMethodDecl>(FD);
      MD && MD->isImplicitObjectMemberFunction())
    ++Operands;

  if (OO == OO_PlusPlus || OO == OO_MinusMinus)
    return Form(Operands == 2 ? MetaOperatorForm::Postfix
                              : MetaOperatorForm::Prefix);
  return Form(Operands == 1 ? MetaOperatorForm::Prefix
                            : MetaOperatorForm::Binary);
}

bool source_location_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  // An overload set's location is its first candidate's.
  if (RV.isReflectedOverloadSet())
    RV = makeReflection(RV.getReflectedOverloadSet()->decls().front());

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
    return findTypeDeclLoc(Result, C, Evaluator, ResultTy,
                           RV.getReflectedType());
  case ReflectionKind::Declaration:
    return findDeclLoc(Result, C, Evaluator, ResultTy, RV.getReflectedDecl());
  case ReflectionKind::Template: {
    TemplateName TName = RV.getReflectedTemplate();
    return findDeclLoc(Result, C, Evaluator, ResultTy,
                       TName.getAsTemplateDecl());
  }
  case ReflectionKind::Namespace:
    return findDeclLoc(Result, C, Evaluator, ResultTy,
                       RV.getReflectedNamespace());
  case ReflectionKind::EntityProxy:
    return findDeclLoc(Result, C, Evaluator, ResultTy,
                       RV.getReflectedEntityProxy());
  case ReflectionKind::Parameter:
    return findDeclLoc(Result, C, Evaluator, ResultTy,
                       RV.getReflectedParameter());
  case ReflectionKind::BaseSpecifier:
    return findBaseSpecLoc(Result, C, Evaluator, ResultTy,
                           RV.getReflectedBaseSpecifier());
  case ReflectionKind::Annotation:
    return findAnnotLoc(Result, C, Evaluator, ResultTy,
                        RV.getReflectedAnnotation());
  case ReflectionKind::Expression: {
    SourceLocExpr *SLE = new (C) SourceLocExpr(
        C, SourceLocIdentKind::SourceLocStruct, ResultTy,
        RV.getReflectedExpression()->getBeginLoc(), SourceLocation(),
        /*ParentContext=*/nullptr);
    return !Evaluator(Result, SLE, true);
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Null:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
    return findDeclLoc(Result, C, Evaluator, ResultTy, nullptr);
  }
  llvm_unreachable("unknown reflection kind");
}

bool type_of(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
    return Diagnoser(Range.getBegin(), diag::metafn_no_associated_property)
        << DescriptionOf(RV) << 0 << Range;
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    QualType QT = desugarType(RV.getTypeOfReflectedResult(C),
                              /*UnwrapAliases=*/true, /*DropCV=*/false,
                              /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::Expression: {
    // The type of a reflected expression follows decltype: the declared type
    // of an unparenthesized id-expression or member access, otherwise the
    // expression's type adjusted for its value category.
    Expr *E = RV.getReflectedExpression();
    QualType QT;
    if (const auto *DRE = dyn_cast<DeclRefExpr>(E))
      QT = DRE->getDecl()->getType();
    else if (const auto *ME = dyn_cast<MemberExpr>(E);
             ME && isa<FieldDecl, VarDecl>(ME->getMemberDecl()))
      QT = ME->getMemberDecl()->getType();
    else
      QT = C.getReferenceQualifiedType(E);
    // A variable declared with 'auto' has its declared type in terms of the
    // placeholder; report the type it was deduced to.
    QT = stripDeducedTypeSugar(C, QT);
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                     /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::Declaration: {
    ValueDecl *VD = cast<ValueDecl>(RV.getReflectedDecl());
    if (isa<CXXConstructorDecl, CXXDestructorDecl, BindingDecl>(VD))
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 0 << DescriptionOf(RV) << Range;

    if (auto *FD = dyn_cast<FunctionDecl>(VD))
      if (auto Why = pendingType(Meta, FD, Range.getBegin()))
        return DiagnoseNotYetKnown(Diagnoser, Range, NYK_Type, FD, *Why);

    QualType QT = desugarType(VD->getType(),
                              /*UnwrapAliases=*/ true, /*DropCV=*/false,
                              /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::Parameter: {
    ParmVarDecl *PVD = RV.getReflectedParameter();
    QualType QT = desugarType(PVD->getType(),
                              /*UnwrapAliases=*/ true, /*DropCV=*/true,
                              /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::BaseSpecifier: {
    QualType QT = RV.getReflectedBaseSpecifier()->getType();
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                     /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::DataMemberSpec:
  {
    QualType QT = RV.getReflectedDataMemberSpec()->Ty;
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                     /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::Annotation: {
    QualType QT = RV.getReflectedAnnotation()->getArg()->getType();
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/true,
                     /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  }
  llvm_unreachable("unknown reflection kind");
}

// has_parent(r): whether parent_of(r) is a constant expression. It answers by
// asking parent_of itself, so the two cannot disagree: the global namespace,
// entities with C language linkage, types that are neither class nor
// enumeration types, and reflections of anything other than an entity or a
// direct base class relationship have no parent.
bool has_parent(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  // An argument that is not a constant expression is an error, not a
  // reflection without a parent.
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Scratch;
  decltype(Diagnoser) SwallowDiags{};
  bool NoParent =
      parent_of(Scratch, C, Meta, Evaluator, SwallowDiags, AllowInjection,
                C.MetaInfoTy, Range, Args, ContainingDecl);
  return SetAndSucceed(Result, makeBool(C, !NoParent));
}

bool parent_of(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  auto DiagWrapper = [&](unsigned DiagId) {
    if (DiagId && Diagnoser)
      return bool(Diagnoser(Range.getBegin(), DiagId)
          << DescriptionOf(RV) << Range);

    return DiagId > 0;
  };

  if (RV.isReflectedOverloadSet())
    if (NamedDecl *ND =
            agreeingCandidate(RV.getReflectedOverloadSet(), ScopeOfCandidate))
      RV = makeReflection(ND);

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    if (Diagnoser)
      return Diagnoser(Range.getBegin(), diag::metafn_no_associated_property)
          << DescriptionOf(RV) << 1 << Range;
    return true;
  case ReflectionKind::Type: {
    if (TemplateName TName = findTemplateOfType(RV.getReflectedType());
        !TName.isNull())
      return DiagWrapper(parentOf(Result, TName.getAsTemplateDecl()));

    return DiagWrapper(parentOf(Result, findTypeDecl(RV.getReflectedType())));
  }
  case ReflectionKind::Declaration: {
    if (TemplateName TName = findTemplateOfDecl(RV.getReflectedDecl());
        !TName.isNull())
      return DiagWrapper(parentOf(Result, TName.getAsTemplateDecl()));

    return DiagWrapper(parentOf(Result, RV.getReflectedDecl()));
  }
  case ReflectionKind::Template: {
    return DiagWrapper(parentOf(Result,
                                RV.getReflectedTemplate().getAsTemplateDecl()));
  }
  case ReflectionKind::Parameter: {
    return DiagWrapper(parentOf(Result, RV.getReflectedParameter()));
  }
  case ReflectionKind::Namespace:
    if (isa<TranslationUnitDecl>(RV.getReflectedNamespace())) {
      if (Diagnoser)
        return Diagnoser(Range.getBegin(), diag::metafn_no_associated_property)
            << DescriptionOf(RV) << 1 << Range;
      return true;
    }
    return DiagWrapper(parentOf(Result, RV.getReflectedNamespace()));
  case ReflectionKind::EntityProxy:
    return DiagWrapper(parentOf(Result, RV.getReflectedEntityProxy()));
  case ReflectionKind::BaseSpecifier: {
    CXXRecordDecl *RD = RV.getReflectedBaseSpecifier()->getDerived();
    QualType QT = desugarType(C.getCanonicalTagType(RD),
                              /*UnwrapAliases=*/true, /*DropCV=*/false,
                              /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  }
  llvm_unreachable("unknown reflection kind");
}

bool underlying_entity_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Declaration:
  case ReflectionKind::Template:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, RV);
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                     /*DropRefs=*/false);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  case ReflectionKind::Namespace: {
    Decl *NS = RV.getReflectedNamespace();
    if (auto *A = dyn_cast<NamespaceAliasDecl>(NS))
      NS = A->getNamespace();
    return SetAndSucceed(Result, makeReflection(NS));
  }
  case ReflectionKind::EntityProxy:
    return SetAndSucceed(Result, MaybeUnproxy(C, RV));
  }
  llvm_unreachable("unknown reflection kind");
}

bool proxied_entity_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser,bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Declaration:
  case ReflectionKind::Namespace:
  case ReflectionKind::Template:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "an entity proxy");
  case ReflectionKind::EntityProxy:
    return SetAndSucceed(Result, MaybeUnproxy(C, RV, false));
  }
  llvm_unreachable("unknown reflection kind");
}

bool object_of(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Object:
    return SetAndSucceed(Result, RV);
  case ReflectionKind::Declaration: {
    VarDecl *VD = dyn_cast<VarDecl>(RV.getReflectedDecl());
    if (!VD)
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 1 << DescriptionOf(RV) << Range;

    Meta.EnsureInstantiated(VD, Args[0]->getSourceRange());

    QualType QT = VD->getType();
    if (auto *LVRT = dyn_cast<LValueReferenceType>(QT)) {
      QT = LVRT->getPointeeType();
    }

    Expr *Synthesized = DeclRefExpr::Create(C,
                                            NestedNameSpecifierLoc(),
                                            SourceLocation(), VD, false,
                                            Range.getBegin(), QT,
                                            VK_LValue, VD, nullptr);
    APValue Value;
    if (!Evaluator(Value, Synthesized, false) || !Value.isLValue())
      return true;

    APValue OV = Value.Lift(QualType{});
    return SetAndSucceed(Result, OV);
  }
  case ReflectionKind::Null:
  case ReflectionKind::Value:
  case ReflectionKind::Type:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::Template:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 1 << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

/// The value of a macro's argument as a constant expression. It is evaluated
/// as a template argument would be: manifestly constant-evaluated. That
/// matters for a converted argument (a string literal bound to a
/// std::string_view parameter), whose conversion may take a different path
/// when constant-evaluated. A glvalue argument's value is read from the
/// object it names.
static bool evaluateMacroArgument(const Expr *E, ASTContext &C, APValue *Out) {
  if (E->isValueDependent())
    return false;
  if (!E->isPRValue()) {
    APValue Scratch;
    return E->isCXX11ConstantExpr(C, Out ? Out : &Scratch);
  }
  Expr::EvalResult ER;
  SmallVector<PartialDiagnosticAt, 4> Notes;
  ER.Diag = &Notes;
  if (!E->EvaluateAsConstantExpr(ER, C) || ER.HasSideEffects || !Notes.empty())
    return false;
  if (Out)
    *Out = std::move(ER.Val);
  return true;
}

// The reflection reflect_constant produces for the constant 'V' of type 'Ty'
// (P4340): its value, normalized -- string literals a pointer (or subobject)
// points into interned, customized subobjects replaced -- except that a value
// of class type is a template parameter object, so the result is a reflection
// of that object: the object a user-provided 'operator template' returns (a
// variable's object or a subobject of one), or else the interned
// TemplateParamObjectDecl for the normalized value.
// reflect_constant, constant_of, and annotations all go through here, so that
// they agree with each other and with template_arguments_of.
static bool liftAsTemplateArgument(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, QualType Ty, APValue V,
                                   SourceLocation Loc) {
  if (Ty->isRecordType()) {
    APValue Custom;
    if (Meta.NormalizeReflectConstant(Ty, V, Custom, Loc))
      return true;
    if (Custom.isLValue())
      V = std::move(Custom);
    else
      V = APValue(APValue::LValueBase{C.getTemplateParamObjectDecl(Ty, V)},
                  CharUnits::Zero(), {}, /*OnePastTheEnd=*/false,
                  /*IsNullPtr=*/false);
    return SetAndSucceed(Result, V.Lift(QualType{}));
  }
  if (Ty->isPointerType()) {
    APValue Unused;
    if (Meta.NormalizeReflectConstant(Ty, V, Unused, Loc))
      return true;
  }
  return SetAndSucceed(Result, V.Lift(Ty));
}

bool constant_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Value:
    return SetAndSucceed(Result, RV);
  case ReflectionKind::Object: {
    if (!RV.getTypeOfReflectedResult(C)->isStructuralType())
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 2 << "an object of non-structural type" << Range;

    QualType ObjectTy = RV.getTypeOfReflectedResult(C);
    Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(), ObjectTy, VK_LValue);
    Expr *CE = ConstantExpr::Create(C, OVE, RV.getReflectedObject());

    Expr::EvalResult ER;
    if (!CE->EvaluateAsRValue(ER, C, true))
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 2 << "an object not usable in constant expressions" << Range;

    APValue Constant = ER.Val;
    QualType ConstantTy = ComputeResultType(RV.getTypeOfReflectedResult(C),
                                            Constant);
    return liftAsTemplateArgument(Result, C, Meta, ConstantTy, Constant,
                                  Range.getBegin());
  }
  case ReflectionKind::Declaration: {
    ValueDecl *Decl = RV.getReflectedDecl();

    APValue Constant;
    QualType QT;
    if (auto *VD = dyn_cast<VarDecl>(Decl)) {
      if (!VD->isUsableInConstantExpressions(C))
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 2 << "a variable not usable in constant expressions" << Range;

      QT = VD->getType();
      if (auto *LVRT = dyn_cast<LValueReferenceType>(QT))
        QT = LVRT->getPointeeType();

      Expr *Synthesized = DeclRefExpr::Create(C, NestedNameSpecifierLoc(),
                                              SourceLocation(), VD, false,
                                              Range.getBegin(), QT,
                                              VK_LValue, Decl, nullptr);
      if (!Evaluator(Constant, Synthesized, true))
        llvm_unreachable("failed to evaluate variable usable in constant "
                         "expressions");
    } else if (isa<EnumConstantDecl>(Decl)) {
      Expr *Synthesized = DeclRefExpr::Create(C, NestedNameSpecifierLoc(),
                                              SourceLocation(), Decl, false,
                                              Range.getBegin(), Decl->getType(),
                                              VK_PRValue, Decl, nullptr);
      QT = Synthesized->getType();

      Expr::EvalResult ER;
      if (!Synthesized->EvaluateAsConstantExpr(ER, C))
        llvm_unreachable("failed to evaluate enumerator constant");
      Constant = ER.Val;
    } else if (auto *TPOD = dyn_cast<TemplateParamObjectDecl>(Decl)) {
      Constant = TPOD->getValue();
      QT = TPOD->getType();
    } else {
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 2 << DescriptionOf(RV) << Range;
    }

    QualType ConstantTy = ComputeResultType(QT, Constant);
    return liftAsTemplateArgument(Result, C, Meta, ConstantTy, Constant,
                                  Range.getBegin());
  }
  case ReflectionKind::Annotation: {
    CXX26AnnotationAttr *A = RV.getReflectedAnnotation();
    APValue Constant = RV.getReflectedAnnotation()->getValue();

    QualType ConstantTy = desugarType(A->getArg()->getType(),
                                      /*UnwrapAliases=*/true, /*DropCV=*/true,
                                      /*DropRefs=*/false);
    return liftAsTemplateArgument(Result, C, Meta, ConstantTy, Constant,
                                  Range.getBegin());
  }
  case ReflectionKind::Expression: {
    // The argument of an expression macro: the value it has as a constant
    // expression, which is how a macro turns an operand into a template
    // argument (e.g. 'elems[0]' expanding to 'get<0>(elems)').
    const Expr *E = RV.getReflectedExpression();
    APValue Constant;
    if (!evaluateMacroArgument(E, C, &Constant))
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 2 << "an expression that is not a constant expression" << Range;

    QualType ConstantTy = ComputeResultType(E->getType(), Constant);
    return liftAsTemplateArgument(Result, C, Meta, ConstantTy, Constant,
                                  Range.getBegin());
  }
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 2 << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

// Whether the reflected macro argument is a constant expression, i.e. whether
// constant_of would succeed on it. Any other reflection kind is 'false'.
bool is_constant_expression(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsConstant = false;
  if (RV.getReflectionKind() == ReflectionKind::Expression) {
    const Expr *E = RV.getReflectedExpression();
    IsConstant = evaluateMacroArgument(E, C, nullptr);
  }
  return SetAndSucceed(Result, makeBool(C, IsConstant));
}

// Speculatively parse a token sequence as a single expression at the
// expansion site (diagnostics suppressed). Returns a reflection of the
// parsed expression, or the null reflection if the tokens do not form a
// valid expression there. This is what lets a macro implement a
// ranges::begin-style ladder: probe "auto(\(e).begin())", inspect the
// result's type, and interpolate the already-parsed expression on success.
bool test_expression(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  APValue TS;
  if (!Evaluator(TS, Args[0], true))
    return true;
  if (!TS.isTokenSequence())
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 2 << "a value that is not a token sequence" << Range;

  Expr *E = Meta.TestExpression(TS.getTokenSequence(), Range.getBegin());
  if (!E)
    return SetAndSucceed(Result, makeReflection(nullptr));
  return SetAndSucceed(Result, APValue(ReflectionKind::Expression, E));
}

// View a reflected expression as an lvalue, as if it had been bound to
// 'auto&& tmp' and then named: identity for an lvalue, an lvalue view for an
// xvalue, and a materialized temporary (living until the end of the
// enclosing full-expression) for a prvalue. This is how a macro reproduces
// the semantics of a function's named parameter -- e.g. the 't' of
// [range.access.begin] -- for an operand it received unevaluated.
bool as_lvalue(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (RV.getReflectionKind() != ReflectionKind::Expression)
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 2 << DescriptionOf(RV) << Range;

  Expr *E = RV.getReflectedExpression();
  if (E->isLValue())
    return SetAndSucceed(Result, RV);

  Expr *View;
  if (E->isXValue()) {
    // The object already exists; only the view changes. A unique opaque
    // value keeps the source-expression chain intact for the evaluate-once
    // analysis and is emitted in place.
    auto *OVE = new (C) OpaqueValueExpr(E->getExprLoc(), E->getType(),
                                        VK_LValue, OK_Ordinary, E);
    OVE->setIsUnique(true);
    View = OVE;
  } else {
    View = new (C) MaterializeTemporaryExpr(E->getType(), E,
                                            /*BoundToLvalueReference=*/true);
  }
  return SetAndSucceed(Result, APValue(ReflectionKind::Expression, View));
}

bool macro_expansion_context(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  // ContainingDecl is threaded from the macro invocation's enclosing context,
  // so this reflects where the expansion lands rather than where the macro was
  // defined. Every expansion position has one: a function (expression
  // position, or declaration position inside a function), a class (a member
  // declaration), or a namespace.
  if (!ContainingDecl)
    return Diagnoser(Range.getBegin(), diag::metafn_no_macro_expansion_context)
        << Range;

  if (auto *RD = dyn_cast<CXXRecordDecl>(ContainingDecl))
    return SetAndSucceed(Result, makeReflection(C.getCanonicalTagType(RD)));

  return SetAndSucceed(Result, makeReflection(ContainingDecl));
}

bool injection_context(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser,
                       bool AllowInjection, QualType ResultTy,
                       SourceRange Range, ArrayRef<Expr *> Args,
                       Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);

  if (!AllowInjection || !ContainingDecl)
    return Diagnoser(Range.getBegin(), diag::metafn_no_injection_context)
        << Range;

  Decl *Ctx = ContainingDecl;
  if (auto *TD = dyn_cast<TagDecl>(Ctx)) {
    // Annotation callbacks (on_complete, on_template_defined, inject_members):
    // a unary queue_injection targets the nearest namespace enclosing the type.
    Ctx = cast<Decl>(TD->getDeclContext()->getEnclosingNamespaceContext());
  } else {
    // Consteval block: walk out of ConstevalBlockDecl and any non-scope
    // contexts (e.g. linkage specs) to the enclosing function, class, or
    // namespace.
    while (!isa<FunctionDecl, RecordDecl, NamespaceDecl, TranslationUnitDecl>(
        Ctx)) {
      if (auto *DC = Ctx->getDeclContext())
        Ctx = cast<Decl>(DC);
      else
        break;
    }
  }

  if (auto *RD = dyn_cast<CXXRecordDecl>(Ctx))
    return SetAndSucceed(Result, makeReflection(C.getCanonicalTagType(RD)));

  return SetAndSucceed(Result, makeReflection(Ctx));
}

// In a templated invocation context, ends the macro's evaluation so that the
// expansion waits for instantiation, where the macro is evaluated again (and
// this is a no-op). The caller recognizes the note; it is not an error.
bool expand_at_instantiation(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl) {
  assert(ResultTy == C.BoolTy);

  if (!ContainingDecl)
    return Diagnoser(Range.getBegin(),
                     diag::metafn_no_expand_at_instantiation_context)
           << Range;

  if (cast<DeclContext>(ContainingDecl)->isDependentContext())
    return Diagnoser(Range.getBegin(), diag::metafn_expand_at_instantiation)
           << Range;

  return SetAndSucceed(Result, makeBool(C, true));
}

// Reads a (length, const char *) argument pair produced by flattening a
// string_view in the library wrapper. Mirrors the technique used by
// data_member_spec.
// Reads 'Len' characters (char or char8_t) at the pointer 'DataArg'. A string
// literal -- the usual case for a name -- is copied directly; anything else
// (a std::string's buffer, say) is read one character at a time.
static bool readCharacters(ASTContext &C, EvalFn Evaluator, SourceRange Range,
                           Expr *DataArg, uint64_t Len, std::string &Out) {
  Out.clear();
  if (Len == 0)
    return true;

  // (The pointer itself, which may point into a local or heap object: no
  // constant-expression check on it.)
  APValue Ptr;
  if (!Evaluator(Ptr, DataArg, /*ConvertToRValue=*/false))
    return false;
  if (Ptr.isLValue() && !Ptr.isNullPointer())
    if (const auto *E = Ptr.getLValueBase().dyn_cast<const Expr *>())
      if (const auto *SL = dyn_cast<StringLiteral>(E);
          SL && SL->getCharByteWidth() == 1) {
        uint64_t Offset = Ptr.getLValueOffset().getQuantity();
        StringRef Bytes = SL->getBytes();
        if (Offset + Len <= Bytes.size()) {
          Out.assign(Bytes.data() + Offset, Len);
          return true;
        }
      }

  QualType CharTy = DataArg->getType()->getPointeeType();
  Out.assign(Len, '\0');
  for (uint64_t K = 0; K < Len; ++K) {
    llvm::APInt Idx(C.getTypeSize(C.getSizeType()), K, false);
    Expr *Synthesized = IntegerLiteral::Create(C, Idx, C.getSizeType(),
                                               DataArg->getExprLoc());
    Synthesized = new (C) ArraySubscriptExpr(
        DataArg, Synthesized, CharTy, VK_LValue, OK_Ordinary, Range.getBegin());
    if (Synthesized->isValueDependent() || Synthesized->isTypeDependent())
      return false;
    APValue Char;
    if (!Evaluator(Char, Synthesized, true))
      return false;
    Out[K] = static_cast<char>(Char.getInt().getExtValue());
  }
  return true;
}

static bool readStringArguments(ASTContext &C, EvalFn Evaluator,
                                SourceRange Range, Expr *LenArg, Expr *DataArg,
                                std::string &Out) {
  APValue Scratch;
  if (!Evaluator(Scratch, LenArg, true))
    return false;
  return readCharacters(C, Evaluator, Range, DataArg,
                        Scratch.getInt().getZExtValue(), Out);
}

// Reads a std::meta::declaration_name, passed as (data, size, operator): an
// operator function name if 'operator' is nonzero, else an identifier, which
// must be valid. Returns true on error (diagnosed, or evaluation failure).
static bool readDeclarationName(ASTContext &C, EvalFn Evaluator,
                                DiagFn Diagnoser, SourceRange Range,
                                Expr *DataArg, Expr *SizeArg, Expr *OpArg,
                                DeclarationName &Name) {
  APValue OpV;
  if (!Evaluator(OpV, OpArg, true))
    return true;
  if (uint64_t OpIndex = OpV.getInt().getZExtValue()) {
    OverloadedOperatorKind OO = getOverloadedOperatorForMetaIndex(OpIndex);
    if (OO == OO_None)
      return DiagnoseReflectionKind(Diagnoser, Range, "an operator");
    Name = C.DeclarationNames.getCXXOperatorName(OO);
    return false;
  }
  std::string Identifier;
  if (!readStringArguments(C, Evaluator, Range, SizeArg, DataArg, Identifier))
    return true;
  Lexer Lex(Range.getBegin(), C.getLangOpts(), Identifier.data(),
            Identifier.data(), Identifier.data() + Identifier.size(), false);
  if (!Lex.validateIdentifier(Identifier))
    return Diagnoser(Range.getBegin(), diag::metafn_name_invalid_identifier)
           << Identifier << Range;
  Name = &C.Idents.get(Identifier);
  return false;
}

// Lexes 'Text' as C++ source and appends the resulting tokens, following the
// approach of the 'tokenize' builtin.
static void appendLexedTokens(ASTContext &C, StringRef Text,
                              SourceLocation ExpansionLoc,
                              SmallVectorImpl<Token> &Tokens) {
  SmallString<64> Content(Text);
  Content.push_back('\0');

  SourceManager &SM = C.getSourceManager();
  std::unique_ptr<llvm::MemoryBuffer> Buffer =
      llvm::MemoryBuffer::getMemBufferCopy(Content, "<forwarding-call>");
  FileID FID = SM.createFileID(std::move(Buffer));
  SourceLocation BufStartLoc = SM.getLocForStartOfFile(FID);

  const char *BufStart = SM.getCharacterData(BufStartLoc);
  const char *BufEnd = BufStart + Content.size() - 1;

  Lexer RawLex(BufStartLoc, C.getLangOpts(), BufStart, BufStart, BufEnd);

  Token Tok;
  while (true) {
    RawLex.LexFromRawLexer(Tok);
    if (Tok.is(tok::eof))
      break;

    if (Tok.is(tok::raw_identifier)) {
      IdentifierInfo &II = C.Idents.get(StringRef(Tok.getRawIdentifier()));
      Tok.setKind(II.getTokenID());
      Tok.setIdentifierInfo(&II);
    }

    if (Tok.isLiteral() && Tok.getLiteralData()) {
      unsigned Len = Tok.getLength();
      char *StoredData = new (C) char[Len + 1];
      std::memcpy(StoredData, Tok.getLiteralData(), Len);
      StoredData[Len] = '\0';
      Tok.setLiteralData(StoredData);
    }

    SourceLocation SpellingLoc = Tok.getLocation();
    SourceLocation TokExpLoc = SM.createExpansionLoc(
        SpellingLoc, ExpansionLoc, ExpansionLoc, Tok.getLength());
    Tok.setLocation(TokExpLoc);

    Tokens.push_back(Tok);
  }
}

// Resolves a reflection to the method (and enclosing template, if any) it
// designates for cloning purposes. Returns null on unsupported input, with
// *WhyNot set to a diagnosable reason.
static CXXMethodDecl *resolveCloneSource(APValue &RV, NamedDecl *&Source,
                                         const char *&WhyNot) {
  FunctionDecl *FD = nullptr;
  if (RV.isReflectedDecl()) {
    Source = dyn_cast<NamedDecl>(RV.getReflectedDecl());
    FD = dyn_cast_or_null<FunctionDecl>(RV.getReflectedDecl());
  } else if (RV.getReflectionKind() == ReflectionKind::Template) {
    auto *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    Source = TD;
    if (auto *FTD = dyn_cast_or_null<FunctionTemplateDecl>(TD))
      FD = FTD->getTemplatedDecl();
  }
  if (!FD) {
    WhyNot = "operand does not designate a function or function template";
    return nullptr;
  }

  auto *MD = dyn_cast<CXXMethodDecl>(FD);
  if (!MD || MD->isStatic()) {
    WhyNot = "only non-static member functions are supported";
    return nullptr;
  }
  if (isa<CXXConstructorDecl, CXXDestructorDecl, CXXConversionDecl>(MD)) {
    WhyNot = "constructors, destructors, and conversion functions are not "
             "supported";
    return nullptr;
  }
  // Note that a *pure virtual* source is fine: the clone is a fresh
  // declaration in another class, not a redeclaration, so it can have a
  // body -- that is exactly how a mock implements an abstract interface.
  if (MD->isDeleted() || MD->isDefaulted()) {
    WhyNot = "deleted and defaulted functions cannot be cloned";
    return nullptr;
  }
  if (MD->getParent()->isDependentContext()) {
    WhyNot = "the enclosing class must be a concrete type (members of "
             "templates are cloned from a specialization)";
    return nullptr;
  }
  if (MD->getDescribedFunctionTemplate() &&
      !isa<FunctionTemplateDecl>(Source)) {
    WhyNot = "a member function template must be designated by its template "
             "(reflect the template, not a specialization)";
    return nullptr;
  }
  return MD;
}

bool declaration_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                    Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  RV = MaybeUnproxy(C, RV, /*Dealias=*/false);

  // A class template: the description describes only its *template head*
  // (there is no whole-declaration meaning); it is consumed by
  // template_parameter_list_for / template_argument_list_for rather than
  // interpolated directly.
  NamedDecl *Source = nullptr;
  CXXMethodDecl *MD = nullptr;
  if (RV.getReflectionKind() == ReflectionKind::Template) {
    if (auto *CTD = dyn_cast_or_null<ClassTemplateDecl>(
            RV.getReflectedTemplate().getAsTemplateDecl())) {
      if (CTD->getDeclContext()->isDependentContext())
        return Refuse("the enclosing context of the template must be "
                      "concrete");
      Source = CTD;
    }
  }
  // A function type: the description of a member function of that type
  // (its qualifiers become the member's), cloned from an implicit prototype.
  // It has no name of its own, so one must be given.
  bool FromFunctionType = false;
  if (!Source && RV.isReflectedType()) {
    QualType QT = RV.getReflectedType();
    if (const auto *FPT = QT->getAs<FunctionProtoType>()) {
      if (FPT->isVariadic())
        return Refuse("C variadic function types are not supported");
      MD = Meta.FunctionTypePrototype(QT, Range.getBegin());
      Source = MD;
      FromFunctionType = true;
    }
  }
  if (!Source) {
    const char *WhyNot = nullptr;
    MD = resolveCloneSource(RV, Source, WhyNot);
    if (!MD)
      return Refuse(WhyNot);
  }

  // The replacement name, if any (a std::meta::declaration_name): an
  // identifier or an operator function name. Without one, the source's name
  // is kept -- and a function type has no name of its own.
  APValue HasNameV;
  if (!Evaluator(HasNameV, Args[1], true))
    return true;
  std::optional<std::string> Name;
  OverloadedOperatorKind NameOperator = OO_None;
  if (HasNameV.getInt().getBoolValue()) {
    if (!MD)
      return Refuse("a class template head description cannot be renamed");
    DeclarationName DN;
    if (readDeclarationName(C, Evaluator, Diagnoser, Range, Args[2], Args[3],
                            Args[4], DN))
      return true;
    if (DN.getNameKind() == DeclarationName::CXXOperatorName)
      NameOperator = DN.getCXXOverloadedOperator();
    else
      Name = DN.getAsIdentifierInfo()->getName().str();
  } else if (FromFunctionType) {
    return Refuse("a function type has no name: a replacement name is "
                  "required");
  }

  std::string TemplateParamPrefix, ParamPrefix;
  if (!readStringArguments(C, Evaluator, Range, Args[5], Args[6],
                           TemplateParamPrefix) ||
      !readStringArguments(C, Evaluator, Range, Args[7], Args[8], ParamPrefix))
    return true;

  for (const std::string &Prefix : {TemplateParamPrefix, ParamPrefix}) {
    Lexer Lex(Range.getBegin(), C.getLangOpts(), Prefix.data(), Prefix.data(),
              Prefix.data() + Prefix.size(), false);
    std::string Copy = Prefix;
    if (!Lex.validateIdentifier(Copy))
      return Refuse("naming prefixes must be valid identifiers");
  }

  FunctionDeclSpec *FDS = new (C)
      FunctionDeclSpec{Source, std::move(Name), NameOperator,
                       std::move(TemplateParamPrefix), std::move(ParamPrefix)};
  return SetAndSucceed(Result, makeReflection(FDS));
}

bool is_declaration_spec(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  return SetAndSucceed(
      Result, makeBool(C, RV.isReflectedFunctionDeclSpec()));
}

// Shared helper for the declaration transformations: evaluate a description
// operand and produce a modified copy.
static bool transformDeclSpec(APValue &Result, ASTContext &C, EvalFn Evaluator,
                              DiagFn Diagnoser, SourceRange Range, Expr *Arg,
                              llvm::function_ref<bool(FunctionDeclSpec &,
                                                      const char *&)> Apply) {
  APValue RV;
  if (!Evaluator(RV, Arg, true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << "a declaration transformation requires a declaration description"
        << Range;

  FunctionDeclSpec *NewFDS =
      new (C) FunctionDeclSpec(*RV.getReflectedFunctionDeclSpec());
  const char *WhyNot = nullptr;
  if (!Apply(*NewFDS, WhyNot))
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << WhyNot << Range;
  return SetAndSucceed(Result, makeReflection(NewFDS));
}

bool make_override(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  return transformDeclSpec(
      Result, C, Evaluator, Diagnoser, Range, Args[0],
      [](FunctionDeclSpec &FDS, const char *&WhyNot) {
        if (isa<FunctionTemplateDecl>(FDS.Source)) {
          WhyNot = "a member function template cannot be declared override";
          return false;
        }
        if (isa<ClassTemplateDecl>(FDS.Source)) {
          WhyNot = "a class template head description cannot be declared "
                   "override";
          return false;
        }
        FDS.MarkOverride = true;
        return true;
      });
}

bool make_noexcept(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                   Decl *ContainingDecl) {
  return transformDeclSpec(
      Result, C, Evaluator, Diagnoser, Range, Args[0],
      [](FunctionDeclSpec &FDS, const char *&WhyNot) {
        if (isa<ClassTemplateDecl>(FDS.Source)) {
          WhyNot = "a class template head description cannot be declared "
                   "noexcept";
          return false;
        }
        FDS.MarkNoexcept = true;
        return true;
      });
}

bool make_const(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  return transformDeclSpec(
      Result, C, Evaluator, Diagnoser, Range, Args[0],
      [](FunctionDeclSpec &FDS, const char *&WhyNot) {
        if (isa<ClassTemplateDecl>(FDS.Source)) {
          WhyNot = "a class template head description cannot be declared "
                   "const";
          return false;
        }
        FDS.MarkConst = true;
        return true;
      });
}

bool make_macro(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  return transformDeclSpec(
      Result, C, Evaluator, Diagnoser, Range, Args[0],
      [](FunctionDeclSpec &FDS, const char *&WhyNot) {
        if (isa<ClassTemplateDecl>(FDS.Source)) {
          WhyNot = "a class template head description cannot be a macro";
          return false;
        }
        if (FDS.MarkOverride) {
          WhyNot = "a macro cannot override a virtual function";
          return false;
        }
        const auto *FPT =
            FDS.Source->getAsFunction()->getType()->castAs<FunctionProtoType>();
        if (FPT->getMethodQuals().hasVolatile()) {
          WhyNot = "a volatile-qualified member function cannot be a macro";
          return false;
        }
        if (FPT->isVariadic()) {
          WhyNot = "a C variadic function cannot be a macro";
          return false;
        }
        FDS.MarkMacro = true;
        return true;
      });
}

// Resolve the template parameter list a description's source carries, for
// the fragment accessors. Null with a reason if the source is not a
// template.
static TemplateParameterList *headParamsOf(FunctionDeclSpec *FDS,
                                           const char *&WhyNot) {
  if (auto *CTD = dyn_cast<ClassTemplateDecl>(FDS->Source))
    return CTD->getTemplateParameters();
  if (auto *FTD = dyn_cast<FunctionTemplateDecl>(FDS->Source))
    return FTD->getTemplateParameters();
  WhyNot = "the description's source is not a template";
  return nullptr;
}

bool template_parameter_list_for(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();

  APValue KeepDefaults;
  if (!Evaluator(KeepDefaults, Args[1], true))
    return true;

  const char *WhyNot = nullptr;
  if (!headParamsOf(FDS, WhyNot))
    return Refuse(WhyNot);

  // One annotation token; the parser materializes the cloned parameters
  // when it reaches it inside a written template<...> list, so constrained
  // parameters keep their semantic bindings.
  auto *TPS = new (C) TemplateParamListSpec{
      FDS, KeepDefaults.getInt().getBoolValue()};
  Token Tok;
  Tok.startToken();
  Tok.setKind(tok::annot_template_param_spec);
  Tok.setLocation(Range.getBegin());
  Tok.setAnnotationEndLoc(Range.getBegin());
  Tok.setAnnotationValue(static_cast<void *>(TPS));
  Token Toks[] = {Tok};
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool template_argument_list_for(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_forward_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();

  const char *WhyNot = nullptr;
  TemplateParameterList *TPL = headParamsOf(FDS, WhyNot);
  if (!TPL)
    return Refuse(WhyNot);

  // 'T0, T1...': the cloned parameters spelled by name, packs expanded. A
  // pack anywhere but last makes the resulting template argument list a
  // non-deduced context ([temp.deduct.type]), so a specialization written
  // with it could never be matched; refuse, exactly as forwarding_call_for
  // refuses the analogous explicit-argument list.
  std::string List;
  for (unsigned I = 0, N = TPL->size(); I != N; ++I) {
    bool IsPack = TPL->getParam(I)->isTemplateParameterPack();
    if (IsPack && I + 1 != N)
      return Refuse("a template parameter pack followed by more template "
                    "parameters cannot be forwarded as a deducible "
                    "argument list");
    if (I != 0)
      List += ", ";
    const NamedDecl *Param = TPL->getParam(I);
    if (FDS->PreserveParamNames && Param->getIdentifier())
      List += Param->getName().str();
    else
      List += FDS->TemplateParameterPrefix + std::to_string(I);
    if (IsPack)
      List += "...";
  }

  SmallVector<Token, 16> Toks;
  appendLexedTokens(C, List, Range.getBegin(), Toks);
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

// The spelling of the description's parameters as call arguments:
// 'static_cast<decltype(p0)&&>(p0), p1...' when forwarding, 'p0, p1...' as
// lvalues -- or, for a macro (make_macro), '\(p0), \(p1...)': in the
// expansion, each parameter's argument expression, interpolated (a macro's
// parameters are not variables at the expansion site; an interpolated
// expression keeps its own value category, so 'Forward' doesn't apply).
// Packs expand positionally, so (unlike a template argument list) a
// nonterminal pack is fine here.
static std::string paramNameFor(const FunctionDeclSpec *FDS,
                                const ParmVarDecl *P, unsigned I) {
  if (FDS->PreserveParamNames && P->getIdentifier())
    return P->getName().str();
  return FDS->ParameterPrefix + std::to_string(I);
}

template <typename Fn>
static auto withRespells(ASTContext &C, const FunctionDeclSpec *FDS, Fn &&Body) {
  SmallVector<std::pair<NamedDecl *, DeclarationName>, 4> SavedNames;
  if (FDS->EnclosingTemplateParams && !FDS->Respells.empty()) {
    for (NamedDecl *Param : *FDS->EnclosingTemplateParams) {
      if (!Param->getIdentifier())
        continue;
      StringRef Name = Param->getName();
      for (const auto &[From, To] : FDS->Respells) {
        if (Name == From) {
          SavedNames.emplace_back(Param, Param->getDeclName());
          Param->setDeclName(&C.Idents.get(To));
          break;
        }
      }
    }
  }
  auto Restore = llvm::scope_exit([&] {
    for (auto &[Param, OrigName] : SavedNames)
      Param->setDeclName(OrigName);
  });
  return Body();
}

static std::string printTypeWithRespells(ASTContext &C,
                                         const FunctionDeclSpec *FDS,
                                         QualType QT, StringRef PlaceHolder) {
  return withRespells(C, FDS, [&] {
    PrintingPolicy Policy = C.getPrintingPolicy();
    Policy.SuppressTagKeyword = true;
    Policy.Bool = true;
    std::string Out;
    llvm::raw_string_ostream OS(Out);
    QT.print(OS, Policy, PlaceHolder);
    return Out;
  });
}

static std::string buildArgumentList(const FunctionDeclSpec *FDS,
                                     const CXXMethodDecl *MD, bool Forward) {
  bool Interpolate = FDS->MarkMacro;
  std::string List;
  for (unsigned I = 0, N = MD->getNumParams(); I != N; ++I) {
    if (I)
      List += ", ";
    std::string PName = paramNameFor(FDS, MD->getParamDecl(I), I);
    bool Pack = MD->getParamDecl(I)->isParameterPack();
    if (Interpolate) {
      List += "\\(" + PName + (Pack ? "...)" : ")");
      continue;
    }
    if (Forward)
      List += "static_cast<decltype(" + PName + ")&&>(" + PName + ")";
    else
      List += PName;
    if (Pack)
      List += "...";
  }
  return List;
}

bool argument_list_for(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_forward_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();

  APValue Forward;
  if (!Evaluator(Forward, Args[1], true))
    return true;

  if (isa<ClassTemplateDecl>(FDS->Source))
    return Refuse("a class template head description has no function "
                  "parameters");
  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());

  if (MD->isExplicitObjectMemberFunction())
    return Refuse("explicit object member functions are not supported (the "
                  "cloned object parameter deduces to the wrapper, not the "
                  "wrapped object)");
  if (MD->getType()->castAs<FunctionProtoType>()->isVariadic())
    return Refuse("a C-style variadic parameter list cannot be forwarded");

  SmallVector<Token, 32> Toks;
  appendLexedTokens(C, buildArgumentList(FDS, MD, Forward.getInt().getBoolValue()),
                    Range.getBegin(), Toks);
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool parse_declaration(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue TSVal, EncVal;
  if (!Evaluator(TSVal, Args[0], true) || !TSVal.isTokenSequence())
    return true;
  if (!Evaluator(EncVal, Args[1], true) || !EncVal.isTokenSequence())
    return true;

  std::string TParamPrefix, ParamPrefix;
  if (!readStringArguments(C, Evaluator, Range, Args[2], Args[3],
                           TParamPrefix) ||
      !readStringArguments(C, Evaluator, Range, Args[4], Args[5], ParamPrefix))
    return true;

  size_t Consumed = 0;
  TemplateParameterList *EnclosingTPL = nullptr;
  NamedDecl *Parsed = Meta.ParseMemberDeclaration(
      TSVal.getTokenSequence(), EncVal.getTokenSequence(), Range.getBegin(),
      Consumed, EnclosingTPL);
  if (!Parsed)
    return Refuse("failed to parse member function declaration");

  FunctionDeclSpec *FDS = new (C) FunctionDeclSpec{
      Parsed, std::nullopt, OO_None, std::move(TParamPrefix),
      std::move(ParamPrefix)};
  FDS->PreserveParamNames = true;
  FDS->ConsumedTokens = Consumed;
  FDS->EnclosingTemplateParams = EnclosingTPL;
  return SetAndSucceed(Result, makeReflection(FDS));
}

bool parse_template_head(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue HeadVal;
  if (!Evaluator(HeadVal, Args[0], true) || !HeadVal.isTokenSequence())
    return true;
  std::string TParamPrefix;
  if (!readStringArguments(C, Evaluator, Range, Args[1], Args[2], TParamPrefix))
    return true;

  ClassTemplateDecl *CTD =
      Meta.ParseTemplateHead(HeadVal.getTokenSequence(), Range.getBegin());
  if (!CTD)
    return Refuse("failed to parse template parameter list");

  FunctionDeclSpec *FDS = new (C) FunctionDeclSpec{
      CTD, std::nullopt, OO_None, std::move(TParamPrefix), "p"};
  FDS->PreserveParamNames = true;
  return SetAndSucceed(Result, makeReflection(FDS));
}

bool parsed_consumed(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << "operand is not a declaration description" << Range;
  return SetAndSucceed(
      Result, APValue(C.MakeIntValue(
                  RV.getReflectedFunctionDeclSpec()->ConsumedTokens,
                  C.getSizeType())));
}

bool parameter_list_for(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser,
                        bool AllowInjection, QualType ResultTy,
                        SourceRange Range, ArrayRef<Expr *> Args,
                        Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue RV, KeepDefaults;
  if (!Evaluator(RV, Args[0], true) || !Evaluator(KeepDefaults, Args[1], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
  if (isa<ClassTemplateDecl>(FDS->Source))
    return Refuse("a class template head description has no function parameters");
  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());

  bool WithDefaults = KeepDefaults.getInt().getBoolValue();
  std::string List = withRespells(C, FDS, [&] {
    std::string Out;
    PrintingPolicy Policy = C.getPrintingPolicy();
    Policy.SuppressTagKeyword = true;
    Policy.Bool = true;
    for (unsigned I = 0, N = MD->getNumParams(); I != N; ++I) {
      if (I)
        Out += ", ";
      const ParmVarDecl *P = MD->getParamDecl(I);
      QualType OrigTy = P->getOriginalType();
      std::string PName = paramNameFor(FDS, P, I);
      llvm::raw_string_ostream OS(Out);
      if (const auto *PET = OrigTy->getAs<PackExpansionType>())
        PET->getPattern().print(OS, Policy, "..." + PName);
      else
        OrigTy.print(OS, Policy, PName);
      if (WithDefaults && P->hasDefaultArg() && !P->hasUnparsedDefaultArg()) {
        if (const Expr *Def = P->getDefaultArg()) {
          OS << " = ";
          Def->printPretty(OS, nullptr, Policy);
        }
      }
    }
    return Out;
  });

  SmallVector<Token, 32> Toks;
  appendLexedTokens(C, List, Range.getBegin(), Toks);
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool parameter_types_for(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
  if (isa<ClassTemplateDecl>(FDS->Source))
    return Refuse("a class template head description has no function parameters");
  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());

  std::string List;
  for (unsigned I = 0, N = MD->getNumParams(); I != N; ++I) {
    if (I)
      List += ", ";
    const ParmVarDecl *P = MD->getParamDecl(I);
    List += printTypeWithRespells(C, FDS, P->getOriginalType(), "");
  }

  SmallVector<Token, 32> Toks;
  appendLexedTokens(C, List, Range.getBegin(), Toks);
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool return_type_for(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
  if (isa<ClassTemplateDecl>(FDS->Source))
    return Refuse("a class template head description has no return type");
  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());

  std::string RetStr = printTypeWithRespells(C, FDS, MD->getReturnType(), "");
  SmallVector<Token, 16> Toks;
  appendLexedTokens(C, RetStr, Range.getBegin(), Toks);
  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool respell(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_clone_declaration)
        << "operand is not a declaration description" << Range;

  std::string From, ToStr;
  if (!readStringArguments(C, Evaluator, Range, Args[1], Args[2], From) ||
      !readStringArguments(C, Evaluator, Range, Args[3], Args[4], ToStr))
    return true;

  FunctionDeclSpec *NewFDS =
      new (C) FunctionDeclSpec(*RV.getReflectedFunctionDeclSpec());
  NewFDS->Respells.emplace_back(std::move(From), std::move(ToStr));
  return SetAndSucceed(Result, makeReflection(NewFDS));
}

bool parameters_mention(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser,
                        bool AllowInjection, QualType ResultTy,
                        SourceRange Range, ArrayRef<Expr *> Args,
                        Decl *ContainingDecl) {
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return SetAndSucceed(Result, makeBool(C, false));
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
  if (isa<ClassTemplateDecl>(FDS->Source) || !FDS->EnclosingTemplateParams)
    return SetAndSucceed(Result, makeBool(C, false));

  std::string Name;
  if (!readStringArguments(C, Evaluator, Range, Args[1], Args[2], Name))
    return true;

  NamedDecl *Target = nullptr;
  for (NamedDecl *P : *FDS->EnclosingTemplateParams) {
    if (P->getIdentifier() && P->getName() == Name) {
      Target = P;
      break;
    }
  }
  if (!Target)
    return SetAndSucceed(Result, makeBool(C, false));

  struct Finder : RecursiveASTVisitor<Finder> {
    NamedDecl *Target;
    bool Found = false;
    explicit Finder(NamedDecl *T) : Target(T) {}
    bool VisitTemplateTypeParmType(TemplateTypeParmType *T) {
      if (T->getDecl() == Target)
        Found = true;
      return !Found;
    }
    bool VisitDeclRefExpr(DeclRefExpr *E) {
      if (E->getDecl() == Target)
        Found = true;
      return !Found;
    }
  } F(Target);

  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());
  for (const ParmVarDecl *P : MD->parameters()) {
    F.TraverseType(P->getOriginalType());
    if (F.Found)
      break;
  }
  return SetAndSucceed(Result, makeBool(C, F.Found));
}

bool forwarding_call_for(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  auto Refuse = [&](const char *Why) {
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_forward_declaration)
        << Why << Range;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedFunctionDeclSpec())
    return Refuse("operand is not a declaration description");
  FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();

  APValue RecvTS;
  if (!Evaluator(RecvTS, Args[1], true) || !RecvTS.isTokenSequence())
    return true;
  TokenSequenceData Recv = RecvTS.getTokenSequence();
  if (Recv.empty())
    return Refuse("the receiver must not be empty");

  if (isa<ClassTemplateDecl>(FDS->Source))
    return Refuse("a class template head description has no call to forward "
                  "(use template_argument_list_for)");

  auto *FTD = dyn_cast<FunctionTemplateDecl>(FDS->Source);
  auto *MD = cast<CXXMethodDecl>(FDS->Source->getAsFunction());
  const auto *Proto = MD->getType()->castAs<FunctionProtoType>();

  if (MD->isExplicitObjectMemberFunction())
    return Refuse("explicit object member functions are not supported (the "
                  "cloned object parameter deduces to the wrapper, not the "
                  "wrapped object)");
  if (Proto->isVariadic())
    return Refuse("a C-style variadic parameter list cannot be forwarded");
  if (FTD) {
    TemplateParameterList *TPL = FTD->getTemplateParameters();
    for (unsigned I = 0, N = TPL->size(); I != N; ++I)
      if (TPL->getParam(I)->isTemplateParameterPack() && I + 1 != N)
        return Refuse("a template parameter pack followed by more template "
                      "parameters cannot be forwarded with an explicit "
                      "template argument list");
  }

  // The member name on the receiver: always the *source* member's name --
  // a renamed clone still forwards to the member it was cloned from.
  std::string MemberName;
  if (IdentifierInfo *II = MD->getIdentifier())
    MemberName = II->getName().str();
  else if (MD->getDeclName().getNameKind() ==
           DeclarationName::CXXOperatorName)
    MemberName = std::string("operator") +
                 getOperatorSpelling(MD->getOverloadedOperator());
  else
    return Refuse("the member's name cannot be spelled in a call");

  SmallVector<Token, 32> Toks;
  SourceLocation Loc = Range.getBegin();

  // Receiver, adjusted for the member's cv- and ref-qualifiers so the call
  // dispatches to the *described* member: a const clone must call the const
  // overload even when the receiver expression is non-const there (mutable
  // member, pointer to mutable storage), and an rvalue-qualified clone must
  // move its receiver. The receiver is always parenthesized so its grouping
  // survives the member access (e.g. a '*ptr' receiver), and is evaluated
  // exactly once (the decltype operand is unevaluated).
  //
  // The cast spells ::std::remove_reference_t, so a translation unit
  // expanding a forwarding call with a qualified member needs <type_traits>
  // (which <meta> already provides).
  Qualifiers MethodQuals = Proto->getMethodQuals();
  RefQualifierKind RQ = Proto->getRefQualifier();
  bool NeedsCast =
      MethodQuals.hasConst() || MethodQuals.hasVolatile() || RQ != RQ_None;
  if (NeedsCast) {
    appendLexedTokens(C, "static_cast<::std::remove_reference_t<decltype((",
                      Loc, Toks);
    Toks.append(Recv.begin(), Recv.end());
    std::string Tail = "))>";
    if (MethodQuals.hasConst())
      Tail += " const";
    if (MethodQuals.hasVolatile())
      Tail += " volatile";
    Tail += (RQ == RQ_RValue) ? "&&" : "&";
    Tail += ">((";
    appendLexedTokens(C, Tail, Loc, Toks);
    Toks.append(Recv.begin(), Recv.end());
    appendLexedTokens(C, "))", Loc, Toks);
  } else {
    appendLexedTokens(C, "(", Loc, Toks);
    Toks.append(Recv.begin(), Recv.end());
    appendLexedTokens(C, ")", Loc, Toks);
  }

  std::string CallText = ".";
  if (FTD)
    CallText += "template ";
  CallText += MemberName;

  if (FTD) {
    CallText += "<";
    TemplateParameterList *TPL = FTD->getTemplateParameters();
    for (unsigned I = 0, N = TPL->size(); I != N; ++I) {
      if (I)
        CallText += ", ";
      CallText += FDS->TemplateParameterPrefix + std::to_string(I);
      if (TPL->getParam(I)->isTemplateParameterPack())
        CallText += "...";
    }
    CallText += ">";
  }

  APValue Forward;
  if (!Evaluator(Forward, Args[2], true))
    return true;

  CallText += "(";
  CallText += buildArgumentList(FDS, MD, Forward.getInt().getBoolValue());
  CallText += ")";

  appendLexedTokens(C, CallText, Loc, Toks);

  return SetAndSucceed(Result, APValue(CreateTokenSequenceData(C, Toks)));
}

bool template_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    TemplateName TName = findTemplateOfType(RV.getReflectedType());
    if (TName.isNull())
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a template specialization");

    return SetAndSucceed(Result, makeReflection(TName));
  }
  case ReflectionKind::Declaration: {
    TemplateName TName = findTemplateOfDecl(RV.getReflectedDecl());
    if (TName.isNull())
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a template specialization");

    return SetAndSucceed(Result, makeReflection(TName));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a template specialization",
                                  DescriptionOf(RV));
    return true;
  }
  llvm_unreachable("unknown reflection kind");
}

static bool CanActAsTemplateArg(const APValue &RV) {
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
    return true;
  case ReflectionKind::Declaration:
    return (!isa<FieldDecl>(RV.getReflectedDecl()));
  case ReflectionKind::Template: {
    TemplateDecl *TDecl = RV.getReflectedTemplate().getAsTemplateDecl();
    return isa<ClassTemplateDecl, TypeAliasTemplateDecl>(TDecl);
  }
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::Null:
    return false;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("expected proxies to have been unwrapped before calling");
  }
  llvm_unreachable("unknown reflection kind");
}

static TemplateArgument TArgFromReflection(ASTContext &C, MetaActions &Meta,
                                           EvalFn Evaluator, const APValue &RV,
                                           SourceLocation Loc) {
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
    return RV.getReflectedType().getCanonicalType();
  case ReflectionKind::Object: {
    QualType RefTy = C.getLValueReferenceType(RV.getTypeOfReflectedResult(C));
    return TemplateArgument(C, RefTy, RV.getReflectedObject(), false);
  }
  case ReflectionKind::Value: {
    APValue Lowered = RV.getReflectedValue();
    QualType ResultTy = RV.getTypeOfReflectedResult(C);
    if (Lowered.isInt()) {
      return TemplateArgument(C, Lowered.getInt(), ResultTy.getCanonicalType());
    }
    TemplateArgument TArg(C, ResultTy, Lowered, false);
    return TArg;
  }
  case ReflectionKind::Declaration: {
    ValueDecl *Decl = RV.getReflectedDecl();
    if (Decl->isInvalidDecl())
      break;

    if (!Meta.EnsureInstantiated(Decl, SourceRange(Loc, Loc)))
      return TemplateArgument();

    QualType QT = desugarType(Decl->getType(), /*UnwrapAliases=*/ false,
                              /*DropCV=*/false, /*DropRefs=*/true);

    // Don't worry about the cost of creating an expression here: The template
    // substitution machinery will otherwise create one from the argument
    // anyway, so we aren't really losing any efficiency here.
    Expr *Synthesized =
        DeclRefExpr::Create(C, NestedNameSpecifierLoc(), SourceLocation(), Decl,
                            false, Loc, QT, VK_LValue, Decl, nullptr);

    return TemplateArgument(Synthesized, true);
  }
  case ReflectionKind::Template:
    return TemplateArgument(RV.getReflectedTemplate());
    break;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("expected proxies to have been unwrapped before calling");
  default:
    llvm_unreachable("unimplemented for template argument kind");
  }
  return TemplateArgument();
}

bool SubstituteReflectedTemplate(
    APValue &Result, ASTContext &C, MetaActions &Meta,
    Metafunction::EvaluateFn Evaluator, Metafunction::DiagnoseFn Diagnoser,
    TemplateDecl *TDecl, ArrayRef<TemplateArgument> Args, SourceRange Range,
    SourceLocation TemplateLoc, bool NoDiagnose) {
  auto ElideDiagnosis = [&] {
    return SetAndSucceed(Result, makeReflection(nullptr));
  };
  SmallVector<TemplateArgument, 4> TArgs;
  SmallVector<TemplateArgument, 4> ExpandedTArgs;
  expandTemplateArgPacks(Args, ExpandedTArgs);

  // Lookup cached specialization; if found, return it.
  llvm::FoldingSetNodeID ID;
  {
    ID.AddPointer(TDecl);
    for (const TemplateArgument &TArg : ExpandedTArgs)
      TArg.Profile(ID, C);
  }
  unsigned SubstitutionHash = ID.ComputeHash();
  if (C.checkCachedSubstitution(SubstitutionHash, &Result))
    return false;

  if (!Meta.CheckTemplateArgumentList(TDecl, ExpandedTArgs, NoDiagnose,
                                      TemplateLoc))
    return NoDiagnose ? ElideDiagnosis() : true;
  for (const auto &TArg : ExpandedTArgs)
    if (TArg.getKind() == TemplateArgument::Expression &&
        TArg.getAsExpr()->containsErrors())
      return true;

  if (auto *CTD = dyn_cast<ClassTemplateDecl>(TDecl)) {
    void *InsertPos;
    ClassTemplateSpecializationDecl *TSpecDecl =
          CTD->findSpecialization(ExpandedTArgs, InsertPos);

    if (!TSpecDecl) {
      TSpecDecl = ClassTemplateSpecializationDecl::Create(
            C, CTD->getTemplatedDecl()->getTagKind(),
            CTD->getDeclContext(), Range.getBegin(), Range.getBegin(),
            CTD, ExpandedTArgs, false, nullptr);
      CTD->AddSpecialization(TSpecDecl, InsertPos);
    }
    assert(TSpecDecl);

    APValue RV(ReflectionKind::Type,
               const_cast<Type *>(C.getCanonicalTagType(TSpecDecl).getTypePtr()));
    //C.recordCachedSubstitution(SubstitutionHash, RV);
    return SetAndSucceed(Result, RV);
  }
  if (auto *TATD = dyn_cast<TypeAliasTemplateDecl>(TDecl)) {
    TArgs.clear();
    expandTemplateArgPacks(ExpandedTArgs, TArgs);

    QualType QT = Meta.Substitute(TATD, TArgs, NoDiagnose, Range.getBegin());
    if (QT.isNull())
      return NoDiagnose ? ElideDiagnosis() : true;
    APValue RV = makeReflection(QT);
    //C.recordCachedSubstitution(SubstitutionHash, RV);
    return SetAndSucceed(Result, makeReflection(QT));
  }
  if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TDecl)) {
    FunctionDecl *Spec =
        Meta.Substitute(FTD, ExpandedTArgs, NoDiagnose, Range.getBegin());
    if (!Spec)
      return NoDiagnose ? ElideDiagnosis() : true;

    if (Spec->getReturnType()->isUndeducedType())
      return NoDiagnose ? ElideDiagnosis() :
             Diagnoser(Range.getBegin(), diag::metafn_undeduced_placeholder)
               << Spec << Spec->getType() << Range;

    APValue RV = makeReflection(Spec);
    //C.recordCachedSubstitution(SubstitutionHash, RV);
    return SetAndSucceed(Result, RV);
  }
  if (auto *VTD = dyn_cast<VarTemplateDecl>(TDecl)) {
    TArgs.clear();
    expandTemplateArgPacks(ExpandedTArgs, TArgs);

    VarDecl *Spec = Meta.Substitute(VTD, TArgs, NoDiagnose, Range.getBegin());
    if (!Spec)
      return NoDiagnose ? ElideDiagnosis() : true;

    APValue RV = makeReflection(Spec);
    //C.recordCachedSubstitution(SubstitutionHash, RV);
    return SetAndSucceed(Result, makeReflection(Spec));
  }
  if (auto *CD = dyn_cast<ConceptDecl>(TDecl)) {
    TArgs.clear();
    expandTemplateArgPacks(ExpandedTArgs, TArgs);

    Expr *Spec = Meta.Substitute(CD, TArgs, NoDiagnose, Range.getBegin());
    if (!Spec)
      return NoDiagnose ? ElideDiagnosis() : true;

    APValue SatisfiesConcept;
    if (!Evaluator(SatisfiesConcept, Spec, true))
      llvm_unreachable("failed to evaluate substituted concept");

    APValue RV = SatisfiesConcept.Lift(C.BoolTy);
    //C.recordCachedSubstitution(SubstitutionHash, RV);
    return SetAndSucceed(Result, SatisfiesConcept.Lift(C.BoolTy));
  }
  llvm_unreachable("unimplemented for template kind");
}

bool substitute(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(
      Args[1]->getType()->getPointeeOrArrayElementType()->isReflectionType());
  assert(Args[2]->getType()->isIntegerType());

  APValue Template;
  if (!Evaluator(Template, Args[0], true))
    return true;

  if (!Template.isReflectedTemplate())
    return DiagnoseReflectionKind(Diagnoser, Range, "a template",
                                  DescriptionOf(Template));

  TemplateDecl *TDecl = Template.getReflectedTemplate().getAsTemplateDecl();
  if (TDecl->isInvalidDecl())
    return true;

  APValue DiagnoseAPV;
  if (!Evaluator(DiagnoseAPV, Args[3], true))
    return true;
  bool NoDiagnose = !DiagnoseAPV.getInt().getBoolValue();
  auto ElideDiagnosis = [&] {
    return SetAndSucceed(Result, makeReflection(nullptr));
  };

  SmallVector<TemplateArgument, 4> TArgs;
  {
    // Evaluate how many template arguments were provided.
    APValue NumArgs;
    if (!Evaluator(NumArgs, Args[2], true))
      return true;
    size_t nArgs = NumArgs.getInt().getExtValue();
    TArgs.reserve(nArgs);

    for (uint64_t k = 0; k < nArgs; ++k) {
      llvm::APInt Idx(C.getTypeSize(C.getSizeType()), k, false);
      Expr *Synthesized = IntegerLiteral::Create(C, Idx, C.getSizeType(),
                                                 Args[1]->getExprLoc());

      Synthesized =
          new (C) ArraySubscriptExpr(Args[1], Synthesized, C.MetaInfoTy,
                                     VK_LValue, OK_Ordinary, Range.getBegin());
      if (Synthesized->isValueDependent() || Synthesized->isTypeDependent())
        return true;

      APValue Unwrapped;
      if (!Evaluator(Unwrapped, Synthesized, true) || !Unwrapped.isReflection())
        return true;
      Unwrapped = MaybeUnproxy(C, Unwrapped);
      if (!CanActAsTemplateArg(Unwrapped))
        return NoDiagnose
                   ? ElideDiagnosis()
                   : Diagnoser(Range.getBegin(), diag::metafn_cannot_be_arg)
                         << DescriptionOf(Unwrapped) << 1 << Range;

      TemplateArgument TArg =
          TArgFromReflection(C, Meta, Evaluator, Unwrapped, Range.getBegin());
      if (TArg.isNull())
        return true;
      TArgs.push_back(TArg);
    }
  }

  return SubstituteReflectedTemplate(Result, C, Meta, Evaluator, Diagnoser,
                                     TDecl, TArgs, Range, Args[0]->getExprLoc(),
                                     NoDiagnose);
}

bool extract(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(Args[1]->getType()->isReflectionType());

  bool ReturnsLValue = false;
  QualType RawResultTy = ResultTy;
  if (auto *LVRT = dyn_cast<LValueReferenceType>(ResultTy)) {
    ReturnsLValue = true;
    ResultTy = LVRT->getPointeeType();
  }

  auto extractLambda = [&](APValue &Out, CXXRecordDecl *RD) -> bool {
    if (!RD->isCapturelessLambda())
      return true;

    CXXMethodDecl *CallOp = RD->getLambdaStaticInvoker();
    QualType LambdaPtrTy = C.getPointerType(CallOp->getType());

    if (LambdaPtrTy.getCanonicalType().getTypePtr() !=
        ResultTy.getCanonicalType().getTypePtr())
      return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
          << 0 << C.getCanonicalTagType(RD) << 0 << ResultTy << Range;

    // If not already done, generate a fake body for the call-operator.
    // The real body is generated during CodeGen.
    if (!CallOp->hasBody()) {
      CallOp->markUsed(C);
      CallOp->setReferenced();
      CallOp->setBody(new (C) CompoundStmt(Range.getBegin()));
    }

    APValue CallOpLV(CallOp, CharUnits::Zero(), {}, false, false);
    return SetAndSucceed(Out, CallOpLV);
  };

  APValue RV;
  if (!Evaluator(RV, Args[1], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Object: {
    QualType ObjectTy = RV.getTypeOfReflectedResult(C);

    if (auto *RD = ObjectTy->getAsCXXRecordDecl();
        RD && RD->isLambda() && ResultTy->isPointerType())
      return extractLambda(Result, RD);

    if (ObjectTy.getCanonicalType().getTypePtr() !=
        ResultTy.getCanonicalType().getTypePtr())
      return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
          << 1 << ObjectTy << ReturnsLValue << ResultTy << Range;

    Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(), ObjectTy, VK_LValue);
    Expr *CE = ConstantExpr::Create(C, OVE, RV.getReflectedObject());

    if (!Evaluator(RV, CE, !ReturnsLValue))
      return true;

    return SetAndSucceed(Result, RV);
  }
  case ReflectionKind::Value: {
    QualType ValueTy = RV.getTypeOfReflectedResult(C);
    if (ReturnsLValue)
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract)
          << 1 << DescriptionOf(RV) << Range;

    if (ValueTy.getCanonicalType().getTypePtr() !=
        ResultTy.getCanonicalType().getTypePtr())
      return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
          << 0 << ValueTy << ReturnsLValue << ResultTy << Range;

    return SetAndSucceed(Result, RV.getReflectedValue());
  }
  case ReflectionKind::Annotation: {
    if (ReturnsLValue)
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract)
          << 1 << DescriptionOf(RV) << Range;

    CXX26AnnotationAttr *A = RV.getReflectedAnnotation();
    if (auto *RD = A->getArg()->getType()->getAsCXXRecordDecl();
        RD && RD->isLambda() && ResultTy->isPointerType())
      return extractLambda(Result, RD);

    if (A->getArg()->getType().getCanonicalType().getTypePtr() !=
        ResultTy.getCanonicalType().getTypePtr())
      return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
          << 3 << A->getArg()->getType() << ReturnsLValue << ResultTy << Range;

    return SetAndSucceed(Result, A->getValue());
  }
  case ReflectionKind::Declaration: {
    ValueDecl *Decl = RV.getReflectedDecl();
    Meta.EnsureInstantiated(Decl, Args[1]->getSourceRange());

    // P4340 ext: 'operator template' can't be called directly, so neither
    // can a pointer to it be formed.
    if (auto *FD = dyn_cast<FunctionDecl>(Decl);
        FD && FD->getOverloadedOperator() == OO_Template)
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract)
             << 2 << DescriptionOf(RV) << Range;

    if (auto *FD = dyn_cast<FunctionDecl>(Decl);
        FD && !isa<CXXConstructorDecl, CXXDestructorDecl>(FD))
      if (auto Why = pendingType(Meta, FD, Range.getBegin()))
        return DiagnoseNotYetKnown(Diagnoser, Range, NYK_Address, FD, *Why);

    if (auto *RD = Decl->getType()->getAsCXXRecordDecl();
        RD && RD->isLambda() && ResultTy->isPointerType())
      return extractLambda(Result, RD);

    if (isa<VarDecl, TemplateParamObjectDecl>(Decl)) {
      Expr *Synthesized;
      if (isa<LValueReferenceType>(Decl->getType().getCanonicalType())) {
        // We have a reflection of an object with reference type.
        // Synthesize a 'DeclRefExpr' designating the object, such that constant
        // evaluation resolves the underlying referenced entity.
        ReturnsLValue = true;
        if (RawResultTy.getCanonicalType().getTypePtr() !=
            Decl->getType().getCanonicalType().getTypePtr())
          return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
              << 1 << Decl->getType() << 1 << ResultTy << Range;

        NestedNameSpecifierLocBuilder NNSLocBuilder;
        if (auto *ParentClsDecl = dyn_cast_or_null<CXXRecordDecl>(
                Decl->getDeclContext())) {
          TypeSourceInfo *TSI = C.CreateTypeSourceInfo(
                  C.getCanonicalTagType(ParentClsDecl), 0);
          NNSLocBuilder.Make(C, TSI->getTypeLoc(), Range.getBegin());
        }
        Synthesized = DeclRefExpr::Create(C, NNSLocBuilder.getTemporary(),
                                          SourceLocation(), Decl, false,
                                          Range.getBegin(), ResultTy, VK_LValue,
                                          Decl, nullptr);
      } else if (auto *ArrTy = dyn_cast<ArrayType>(Decl->getType())) {
        QualType Elt = ArrTy->getElementType();
        if (auto *VD = dyn_cast<VarDecl>(Decl)) {
          if (VD->isConstexpr()) {
            Elt.addConst();
          }
        }

        ReturnsLValue = true;
        if (!RawResultTy->isPointerType() || !RawResultTy->getPointeeType().isAtLeastAsQualifiedAs(Elt, C))
          return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
              << 1 << C.getPointerType(Elt) << 1 << ResultTy << Range;

        NestedNameSpecifierLocBuilder NNSLocBuilder;
        if (auto *ParentClsDecl = dyn_cast_or_null<CXXRecordDecl>(
                Decl->getDeclContext())) {
          TypeSourceInfo *TSI = C.CreateTypeSourceInfo(
                  C.getCanonicalTagType(ParentClsDecl), 0);
          NNSLocBuilder.Make(C, TSI->getTypeLoc(), Range.getBegin());
        }

        APValue::LValuePathEntry Path[1] = {APValue::LValuePathEntry::ArrayIndex(0)};
        return SetAndSucceed(Result,
                             APValue(Decl, CharUnits::Zero(), Path, false));
      } else {
        // We have a reflection of a (possibly local) non-reference variable.
        // Synthesize an lvalue by reaching up the call stack.
        if (ResultTy.getCanonicalType().getTypePtr() !=
            Decl->getType().getCanonicalType().getTypePtr())
          return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
              << 0 << Decl->getType() << ReturnsLValue << ResultTy << Range;

        Synthesized = ExtractLValueExpr::Create(C, Range, ResultTy, Decl);
      }

      if (Synthesized->getType().getCanonicalType().getTypePtr() !=
          ResultTy.getCanonicalType().getTypePtr())
        return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
            << 0 << Decl->getType() << ReturnsLValue << ResultTy << Range;
      return !Evaluator(Result, Synthesized, !ReturnsLValue);
    } else if (isa<BindingDecl>(Decl)) {
      return Diagnoser(Range.getBegin(),
                       diag::metafn_extract_structured_binding) << Range;

    } else if (ReturnsLValue) {
      // Only variables may be returned as LValues.
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract)
          << 1 << DescriptionOf(RV);
    } else if (isa<FieldDecl>(Decl) ||
               (isa<CXXMethodDecl>(Decl) &&
                cast<CXXMethodDecl>(Decl)->isImplicitObjectMemberFunction())) {
      // Extracting a non-static member as a pointer to member. (A static or
      // explicit object member function is extracted as an ordinary function
      // pointer, below.)
      if (auto *FD = dyn_cast<FieldDecl>(Decl); FD && FD->isBitField())
        return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract) << 2
            << DescriptionOf(RV) << Range;

      DeclContext *ObjDC = Decl->getDeclContext();
      while (ObjDC &&
             [](DeclContext *DC) {
               if (auto *RD = dyn_cast<CXXRecordDecl>(DC))
                 return RD->isAnonymousStructOrUnion();
               else return DC->isTransparentContext();
             }(ObjDC))
      if (isa<TranslationUnitDecl>(ObjDC))
        // Can happen if Target was a member of a static anonymous union at
        // namespace scope.
        return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract) << 2
            << "a field that is not a member of a class";
      else
        ObjDC = ObjDC->getParent();

      auto *ObjRD = cast<CXXRecordDecl>(ObjDC);
      QualType MemPtrTy = C.getMemberPointerType(
          Decl->getType(), /*Qualifier=*/std::nullopt, ObjRD);
      if (MemPtrTy.getCanonicalType().getTypePtr() !=
          ResultTy.getCanonicalType().getTypePtr())
        return Diagnoser(Range.getBegin(),
                         diag::metafn_extract_entity_type_mismatch)
            << ResultTy << DescriptionOf(RV) << MemPtrTy << Range;

      APValue MemPtrLV(Decl, false, ArrayRef<const CXXRecordDecl *> {});
      return SetAndSucceed(Result, MemPtrLV);
    } else if (auto *ECD = dyn_cast<EnumConstantDecl>(Decl)) {
      if (ECD->getType().getCanonicalType().getTypePtr() !=
          ResultTy.getCanonicalType().getTypePtr())
        return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
            << 2 << Decl->getType() << 0 << ResultTy << Range;

      return SetAndSucceed(Result, APValue(ECD->getInitVal()));
    } else {
      QualType FnPtrTy = C.getPointerType(Decl->getType());
      if (FnPtrTy.getCanonicalType().getTypePtr() !=
          ResultTy.getCanonicalType().getTypePtr())
        return Diagnoser(Range.getBegin(), diag::metafn_extract_type_mismatch)
            << 0 << Decl->getType() << ReturnsLValue << ResultTy << Range;

      return SetAndSucceed(Result, APValue(Decl, CharUnits::Zero(),
                           {}, false, false));
    }
  }
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_extract)
        << (ReturnsLValue ? 1 : 0) << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("invalid reflection type");
}

template <AccessSpecifier Specifier>
bool is_ACCESS(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    bool HasTargetAccess = false;
    if (const Decl *D = findTypeDecl(RV.getReflectedType()))
      HasTargetAccess = (D->getAccess() == Specifier);

    return SetAndSucceed(Result, makeBool(C, HasTargetAccess));
  }
  case ReflectionKind::Declaration: {
    bool HasTargetAccess = (RV.getReflectedDecl()->getAccess() == Specifier);
    return SetAndSucceed(Result, makeBool(C, HasTargetAccess));
  }
  case ReflectionKind::EntityProxy: {
    bool HasTargetAccess = (RV.getReflectedEntityProxy()->getAccess() ==
                            Specifier);
    return SetAndSucceed(Result, makeBool(C, HasTargetAccess));
  }
  case ReflectionKind::Template: {
    const Decl *D = RV.getReflectedTemplate().getAsTemplateDecl();

    bool HasTargetAccess = (D->getAccess() == Specifier);
    return SetAndSucceed(Result, makeBool(C, HasTargetAccess));
  }
  case ReflectionKind::BaseSpecifier: {
    CXXBaseSpecifier *Base = RV.getReflectedBaseSpecifier();
    bool HasTargetAccess = (Base->getAccessSpecifier() == Specifier);
    return SetAndSucceed(Result, makeBool(C, HasTargetAccess));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Parameter:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::Namespace:
    return SetAndSucceed(Result, makeBool(C, false));
  }
  llvm_unreachable("invalid reflection type");
}

template <AccessSpecifier AS>
static inline
bool is_ClassMember_ACCESS(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  [[maybe_unused]] bool scratch
    = is_class_member(Result, C, Meta, Evaluator, Diagnoser,
                      AllowInjection, ResultTy, Range, Args,
                      ContainingDecl);

  if (const bool isClassMember = Result.getInt().getBoolValue();isClassMember) {
    return is_ACCESS<AS>(Result, C, Meta, Evaluator, Diagnoser,
                                AllowInjection, ResultTy, Range, Args,
                                ContainingDecl);
  }
  // fallthrough: base-class relationship
  scratch = is_base(Result, C, Meta, Evaluator, Diagnoser,
                    AllowInjection, ResultTy, Range, Args,
                    ContainingDecl);
  if (const bool isBaseClass = Result.getInt().getBoolValue();isBaseClass) {
    return is_ACCESS<AS>(Result, C, Meta, Evaluator, Diagnoser,
                                AllowInjection, ResultTy, Range, Args,
                                ContainingDecl);
  }
  return false;
}

bool is_public(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
    return is_ClassMember_ACCESS<AS_public>(
      Result, C, Meta, Evaluator, Diagnoser,
      AllowInjection, ResultTy, Range, Args,
      ContainingDecl);
}

bool is_protected(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  return is_ClassMember_ACCESS<AS_protected>(
    Result, C, Meta, Evaluator, Diagnoser,
    AllowInjection, ResultTy, Range, Args,
    ContainingDecl);
}

bool is_private(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  return is_ClassMember_ACCESS<AS_private>(
    Result, C, Meta, Evaluator, Diagnoser,
    AllowInjection, ResultTy, Range, Args,
    ContainingDecl);
}

bool is_virtual(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsVirtual = false;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Declaration: {
    if (auto *MD = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl()))
      IsVirtual = MD->isVirtual();
    return SetAndSucceed(Result, makeBool(C, IsVirtual));
  }
  case ReflectionKind::BaseSpecifier: {
    IsVirtual = RV.getReflectedBaseSpecifier()->isVirtual();
    return SetAndSucceed(Result, makeBool(C, IsVirtual));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, IsVirtual));
  }
  llvm_unreachable("invalid reflection type");
}

bool is_pure_virtual(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsPureVirtual = false;
  if (RV.isReflectedDecl())
    if (const auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      IsPureVirtual = FD->isPureVirtual();

  return SetAndSucceed(Result, makeBool(C, IsPureVirtual));
}

bool is_override(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsOverride = false;
  if (RV.isReflectedDecl())
    if (auto *MD = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl()))
      IsOverride = MD->size_overridden_methods() > 0;

  return SetAndSucceed(Result, makeBool(C, IsOverride));
}

bool is_deleted(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsDeleted = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl())) {
      if (isPendingDefaultedFunction(FD))
        return DiagnoseNotYetKnown(Diagnoser, Range, NYK_Deleted, FD,
                                   NYK_DefaultedInIncompleteClass);
      IsDeleted = FD->isDeleted();
    }

  return SetAndSucceed(Result, makeBool(C, IsDeleted));
}

bool is_defaulted(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsDefaulted = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      IsDefaulted = FD->getMostRecentDecl()->isDefaulted();

  return SetAndSucceed(Result, makeBool(C, IsDefaulted));
}

bool is_explicit(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsExplicit = false;
  if (RV.isReflectedDecl()) {
    if (auto *CtorD = dyn_cast<CXXConstructorDecl>(RV.getReflectedDecl()))
      IsExplicit = CtorD->getExplicitSpecifier().isExplicit();
    else if (auto *ConvD = dyn_cast<CXXConversionDecl>(RV.getReflectedDecl()))
      IsExplicit = ConvD->getExplicitSpecifier().isExplicit();
  }

  return SetAndSucceed(Result, makeBool(C, IsExplicit));
}

bool is_noexcept(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsNoexcept = false;
  if (RV.isReflectedType())
    IsNoexcept = isFunctionOrMethodNoexcept(RV.getReflectedType());
  else if (RV.isReflectedDecl()) {
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      if (auto Why = pendingExceptionSpec(Meta, FD, Range.getBegin()))
        return DiagnoseNotYetKnown(Diagnoser, Range, NYK_Noexcept, FD, *Why);

    IsNoexcept = isFunctionOrMethodNoexcept(RV.getReflectedDecl()->getType());
  }

  return SetAndSucceed(Result, makeBool(C, IsNoexcept));
}

bool is_bit_field(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl()) {
    if (const auto *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl()))
      result = FD->isBitField();
    else if (const auto *BD = dyn_cast<BindingDecl>(RV.getReflectedDecl()))
      result = BD->getBinding()->refersToBitField();
  } else if (RV.isReflectedDataMemberSpec()) {
    result = RV.getReflectedDataMemberSpec()->BitWidth.has_value();
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_enumerator(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    result = isa<EnumConstantDecl>(RV.getReflectedDecl());

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_final(APValue &Result, ASTContext &C, MetaActions &Meta,
              EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
              QualType ResultTy, SourceRange Range,
              ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (auto * recordDecl = dyn_cast<CXXRecordDecl>(RV.getReflectedType()->getAsCXXRecordDecl())) {
      result = recordDecl->hasAttr<FinalAttr>();
    }
  } else if (RV.isReflectedDecl()) {
    if (auto * funcDecl = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl())){
      result = funcDecl->hasAttr<FinalAttr>();
    }
    else if (auto * recordDecl = dyn_cast<CXXRecordDecl>(RV.getReflectedDecl())) {
      result = recordDecl->hasAttr<FinalAttr>();
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_const(APValue &Result, ASTContext &C, MetaActions &Meta,
              EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
              QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
              Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  case ReflectionKind::DeclarationSpec: {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    bool result = FDS->MarkConst;
    if (!result && !isa<ClassTemplateDecl>(FDS->Source))
      result = isConstQualifiedType(FDS->Source->getAsFunction()->getType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Type: {
    bool result = isConstQualifiedType(RV.getReflectedType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Declaration: {
    bool result = isConstQualifiedType(RV.getReflectedDecl()->getType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    bool result = isConstQualifiedType(RV.getTypeOfReflectedResult(C));
    return SetAndSucceed(Result, makeBool(C, result));
  }
  }
  llvm_unreachable("invalid reflection type");
}

bool is_volatile(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  case ReflectionKind::DeclarationSpec: {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    bool result = false;
    if (!isa<ClassTemplateDecl>(FDS->Source))
      result = isVolatileQualifiedType(FDS->Source->getAsFunction()->getType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Type: {
    bool result = isVolatileQualifiedType(RV.getReflectedType());

    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Declaration: {
    bool result = isVolatileQualifiedType(RV.getReflectedDecl()->getType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    bool result = isVolatileQualifiedType(RV.getTypeOfReflectedResult(C));

    return SetAndSucceed(Result, makeBool(C, result));
  }
  }
  llvm_unreachable("invalid reflection type");
}

bool is_mutable_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsMutableMember = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl()))
      IsMutableMember = FD->isMutable();

  return SetAndSucceed(Result, makeBool(C, IsMutableMember));
}

bool is_lvalue_reference_qualified(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args,
                                   Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (auto FT = dyn_cast<FunctionProtoType>(RV.getReflectedType()))
      result = (FT->getRefQualifier() == RQ_LValue);
  } else if (RV.isReflectedDecl()) {
    if (const auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      if (auto FT = dyn_cast<FunctionProtoType>(FD->getType()))
        result = (FT->getRefQualifier() == RQ_LValue);
  } else if (RV.isReflectedFunctionDeclSpec()) {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    if (!isa<ClassTemplateDecl>(FDS->Source))
      if (auto FT = dyn_cast<FunctionProtoType>(
              FDS->Source->getAsFunction()->getType()))
        result = (FT->getRefQualifier() == RQ_LValue);
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_rvalue_reference_qualified(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args,
                                   Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (auto FT = dyn_cast<FunctionProtoType>(RV.getReflectedType()))
      result = (FT->getRefQualifier() == RQ_RValue);
  } else if (RV.isReflectedDecl()) {
    if (const auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      if (auto FT = dyn_cast<FunctionProtoType>(FD->getType()))
        result = (FT->getRefQualifier() == RQ_RValue);
  } else if (RV.isReflectedFunctionDeclSpec()) {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    if (!isa<ClassTemplateDecl>(FDS->Source))
      if (auto FT = dyn_cast<FunctionProtoType>(
              FDS->Source->getAsFunction()->getType()))
        result = (FT->getRefQualifier() == RQ_RValue);
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_static_storage_duration(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl()) {
    if (const auto *VD = dyn_cast<VarDecl>(RV.getReflectedDecl()))
      result = VD->getStorageDuration() == SD_Static;
    else if (isa<TemplateParamObjectDecl>(RV.getReflectedDecl()))
      result = true;
  } else if (RV.isReflectedObject()) {
    result = true;
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_thread_storage_duration(APValue &Result, ASTContext &C,
                                 MetaActions &Meta, EvalFn Evaluator,
                                 DiagFn Diagnoser, bool AllowInjection,
                                 QualType ResultTy, SourceRange Range,
                                 ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (const auto *VD = dyn_cast<VarDecl>(RV.getReflectedDecl()))
      result = VD->getStorageDuration() == SD_Thread;

  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_automatic_storage_duration(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (const auto *VD = dyn_cast<VarDecl>(RV.getReflectedDecl()))
      result = VD->getStorageDuration() == SD_Automatic;

  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_internal_linkage(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (NamedDecl *typeDecl =
            dyn_cast_or_null<NamedDecl>(findTypeDecl(RV.getReflectedType())))
      result = (typeDecl->getFormalLinkage() == Linkage::Internal);
  } else if (RV.isReflectedDecl()) {
    if (const auto *ND = dyn_cast<NamedDecl>(RV.getReflectedDecl()))
      result = (ND->getFormalLinkage() == Linkage::Internal);
  } else if (RV.isReflectedObject()) {
    if (APValue::LValueBase LVBase = RV.getReflectedObject().getLValueBase();
        LVBase.is<const ValueDecl *>()) {
      const ValueDecl *VD = LVBase.get<const ValueDecl *>();
      result = (VD->getFormalLinkage() == Linkage::Internal);
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_module_linkage(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (NamedDecl *typeDecl =
            dyn_cast_or_null<NamedDecl>(findTypeDecl(RV.getReflectedType())))
      result = (typeDecl->getFormalLinkage() == Linkage::Module);
  } else  if (RV.isReflectedDecl()) {
    if (const auto *ND = dyn_cast<NamedDecl>(RV.getReflectedDecl()))
      result = (ND->getFormalLinkage() == Linkage::Module);
  } else if (RV.isReflectedObject()) {
    if (APValue::LValueBase LVBase = RV.getReflectedObject().getLValueBase();
        LVBase.is<const ValueDecl *>()) {
      const ValueDecl *VD = LVBase.get<const ValueDecl *>();
      result = (VD->getFormalLinkage() == Linkage::Module);
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_external_linkage(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (NamedDecl *typeDecl =
            dyn_cast_or_null<NamedDecl>(findTypeDecl(RV.getReflectedType())))
      result = (typeDecl->getFormalLinkage() == Linkage::External ||
                typeDecl->getFormalLinkage() == Linkage::UniqueExternal);
  } else if (RV.isReflectedDecl()) {
    if (const auto *ND = dyn_cast<NamedDecl>(RV.getReflectedDecl()))
      result = (ND->getFormalLinkage() == Linkage::External ||
                ND->getFormalLinkage() == Linkage::UniqueExternal);
  } else if (RV.isReflectedObject()) {
    if (APValue::LValueBase LVBase = RV.getReflectedObject().getLValueBase();
        LVBase.is<const ValueDecl *>()) {
      const ValueDecl *VD = LVBase.get<const ValueDecl *>();
      result = (VD->getFormalLinkage() == Linkage::External ||
                VD->getFormalLinkage() == Linkage::UniqueExternal);
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_linkage(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    if (NamedDecl *typeDecl =
            dyn_cast_or_null<NamedDecl>(findTypeDecl(RV.getReflectedType())))
      result = typeDecl->hasLinkage();
  } else if (RV.isReflectedDecl()) {
    if (const auto *ND = dyn_cast<NamedDecl>(RV.getReflectedDecl()))
      result = ND->hasLinkage();
  } else if (RV.isReflectedObject()) {
    if (APValue::LValueBase LVBase = RV.getReflectedObject().getLValueBase();
        LVBase.is<const ValueDecl *>()) {
      const ValueDecl *VD = LVBase.get<const ValueDecl *>();
      result = (VD->hasLinkage());
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_class_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);
  APValue Scratch;
  bool result = false;

  decltype(Diagnoser) SwallowDiags {};
  if (!parent_of(Scratch, C, Meta, Evaluator, SwallowDiags, AllowInjection,
                 C.MetaInfoTy, Range, Args, ContainingDecl)) {
    assert(Scratch.isReflection());
    // For unscoped enumerators, parent_of will return its enumeration type
    // We need now to lookup context on that type
    if (Scratch.isReflectedType() && Scratch.getReflectedType()->isUnscopedEnumerationType()) {
      Decl *D = findTypeDecl(Scratch.getReflectedType());
      result = D && D->getDeclContext() && D->getDeclContext()->isRecord();
    } else {
      result = Scratch.isReflectedType() &&
              Scratch.getReflectedType()->isRecordType();
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_namespace_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue Scratch;
  bool result = false;

  decltype(Diagnoser) SwallowDiags {};
  if (!parent_of(Scratch, C, Meta, Evaluator, SwallowDiags, AllowInjection,
                 C.MetaInfoTy, Range, Args, ContainingDecl)) {
    assert(Scratch.isReflection());
    result = Scratch.isReflectedNamespace();
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_nonstatic_data_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                              EvalFn Evaluator, DiagFn Diagnoser,
                              bool AllowInjection, QualType ResultTy,
                              SourceRange Range, ArrayRef<Expr *> Args,
                              Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl()) {
    if (auto *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl())) {
      // Unnamed bit-fields are not members, but just about every other field
      // should be a nonstatic data member.
      result = (!FD->isBitField() || FD->getIdentifier());
    }
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_static_member(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Declaration: {
    const ValueDecl *D = cast<ValueDecl>(RV.getReflectedDecl());
    if (const auto *MD = dyn_cast<CXXMethodDecl>(D))
      result = MD->isStatic();
    else if (const auto *VD = dyn_cast<VarDecl>(D))
      result = VD->isStaticDataMember();
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Template: {
    const Decl *D = RV.getReflectedTemplate().getAsTemplateDecl();
    if (const auto *FTD = dyn_cast<FunctionTemplateDecl>(D)) {
      if (const auto *MD = dyn_cast<CXXMethodDecl>(FTD->getTemplatedDecl()))
        result = MD->isStatic();
    } else if (const auto *VTD = dyn_cast<VarTemplateDecl>(D)) {
      if (const auto *VD = dyn_cast<VarDecl>(VTD->getTemplatedDecl()))
        result = VD->isStaticDataMember();
    }
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, result));
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  llvm_unreachable("unknown reflection kind");
}

bool is_base(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedBaseSpecifier()));
}

bool is_data_member_spec(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedDataMemberSpec()));
}

bool is_namespace(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedNamespace()));
}

bool is_function(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    result = isa<const FunctionDecl>(RV.getReflectedDecl());
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_variable(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    result = isa<const VarDecl>(RV.getReflectedDecl());
  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_type(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedType()));
}

bool is_alias(APValue &Result, ASTContext &C, MetaActions &Meta,
              EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
              QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
              Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    bool result = isTypeAlias(RV.getReflectedType());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Namespace: {
    bool result = isa<NamespaceAliasDecl>(RV.getReflectedNamespace());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Template: {
    TemplateDecl *TDecl = RV.getReflectedTemplate().getAsTemplateDecl();
    bool result = isa<TypeAliasTemplateDecl>(TDecl);
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Declaration:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Parameter:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::EntityProxy:
    return SetAndSucceed(Result, makeBool(C, false));
  }
  llvm_unreachable("unknown reflection kind");
}

bool is_entity_proxy(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedEntityProxy()));
}

bool is_complete_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedType()) {
    // If this is a declared type with a reachable definition, ensure that the
    // type is instantiated.
    if (Decl *typeDecl = findTypeDecl(RV.getReflectedType()))
      (void) Meta.EnsureInstantiated(typeDecl, Range);

    result = !RV.getReflectedType()->isIncompleteType();
  }
  return SetAndSucceed(Result, makeBool(C, result));
}

bool has_complete_definition(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
    if (Decl *typeDecl = findTypeDecl(RV.getReflectedType())) {
      if (auto *TD = dyn_cast<TagDecl>(typeDecl))
        result = (TD->getDefinition() != nullptr &&
                  !TD->getDefinition()->isBeingDefined());
    }
    break;
  case ReflectionKind::Declaration: {
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      result = (FD->getDefinition() != nullptr &&
                FD->getDefinition()->hasBody());
    break;
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    break;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }

  return SetAndSucceed(Result, makeBool(C, result));
}

// Whether every part of what's reflected is known at this point (see
// pendingType and friends): a query about one that isn't is not a constant.
bool is_complete_declaration(APValue &Result, ASTContext &C, MetaActions &Meta,
                             EvalFn Evaluator, DiagFn Diagnoser,
                             bool AllowInjection, QualType ResultTy,
                             SourceRange Range, ArrayRef<Expr *> Args,
                             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool Complete = true;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
    // A class or enumeration type is complete once defined (instantiated).
    // Any other type is as complete as it will ever be.
    if (auto *TD =
            dyn_cast_or_null<TagDecl>(findTypeDecl(RV.getReflectedType()))) {
      (void)Meta.EnsureInstantiated(TD, Range);
      Complete = !RV.getReflectedType()->isIncompleteType();
    }
    break;
  case ReflectionKind::Declaration:
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      Complete = !pendingType(Meta, FD, Range.getBegin()) &&
                 !isPendingDefaultedFunction(FD) &&
                 llvm::none_of(FD->parameters(), [](ParmVarDecl *P) {
                   return getMostRecentParmVarDecl(P)->hasUnparsedDefaultArg();
                 });
    break;
  case ReflectionKind::Parameter:
    Complete = !getMostRecentParmVarDecl(RV.getReflectedParameter())
                    ->hasUnparsedDefaultArg();
    break;
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::Expression:
    break;
  }
  return SetAndSucceed(Result, makeBool(C, Complete));
}

bool is_enumerable_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type:
    if (Decl *typeDecl = findTypeDecl(RV.getReflectedType())) {
      if (auto *TD = dyn_cast<TagDecl>(typeDecl)) {
        (void) Meta.EnsureInstantiated(TD, Range);
        result = (TD->getDefinition() != nullptr &&
                  !TD->getDefinition()->isBeingDefined());
      }
    }
    break;
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Declaration:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    break;
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }

  return SetAndSucceed(Result, makeBool(C, result));
}

// is_closure_type(r): whether r is a closure type ([expr.prim.lambda.closure]),
// cv-qualified or not and named directly or through an alias. Like the type
// predicates that the library implements with type traits, it is an error for
// anything other than a type.
bool is_closure_type(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflectedType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a type",
                                  DescriptionOf(RV));

  auto *RD = RV.getReflectedType()->getAsCXXRecordDecl();
  return SetAndSucceed(Result, makeBool(C, RD && RD->isLambda()));
}

bool is_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range,
                 ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedTemplate()));
}

bool is_function_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsFnTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    IsFnTemplate = isa<FunctionTemplateDecl>(TD);
  }
  return SetAndSucceed(Result, makeBool(C, IsFnTemplate));
}

bool is_variable_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsVarTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    IsVarTemplate = isa<VarTemplateDecl>(TD);
  }
  return SetAndSucceed(Result, makeBool(C, IsVarTemplate));
}

bool is_class_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsClsTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    IsClsTemplate = isa<ClassTemplateDecl>(TD);
  }
  return SetAndSucceed(Result, makeBool(C, IsClsTemplate));
}

bool is_alias_template(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsAliasTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    IsAliasTemplate = TD->isTypeAlias();
  }
  return SetAndSucceed(Result, makeBool(C, IsAliasTemplate));
}

bool is_conversion_function_template(APValue &Result, ASTContext &C,
                                     MetaActions &Meta, EvalFn Evaluator,
                                     DiagFn Diagnoser, bool AllowInjection,
                                     QualType ResultTy, SourceRange Range,
                                     ArrayRef<Expr *> Args,
                                     Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsConversionTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      IsConversionTemplate = isa<CXXConversionDecl>(FTD->getTemplatedDecl());
  }
  return SetAndSucceed(Result, makeBool(C, IsConversionTemplate));
}

bool is_operator_function_template(APValue &Result, ASTContext &C,
                                   MetaActions &Meta, EvalFn Evaluator,
                                   DiagFn Diagnoser, bool AllowInjection,
                                   QualType ResultTy, SourceRange Range,
                                   ArrayRef<Expr *> Args,
                                   Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsOperatorTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      IsOperatorTemplate = (FTD->getTemplatedDecl()->getOverloadedOperator() !=
                            OO_None);
  }
  return SetAndSucceed(Result, makeBool(C, IsOperatorTemplate));
}

bool is_literal_operator_template(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsLiteralOperator = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      IsLiteralOperator = FTD->getDeclName().getNameKind() ==
                          DeclarationName::CXXLiteralOperatorName;
  }
  return SetAndSucceed(Result, makeBool(C, IsLiteralOperator));
}

bool is_constructor_template(APValue &Result, ASTContext &C,
                             MetaActions &Meta, EvalFn Evaluator,
                             DiagFn Diagnoser, bool AllowInjection,
                             QualType ResultTy, SourceRange Range,
                             ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsCtorTemplate = false;
  if (RV.isReflectedTemplate()) {
    const TemplateDecl *TD = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TD))
      IsCtorTemplate = isa<CXXConstructorDecl>(FTD->getTemplatedDecl());
  }
  return SetAndSucceed(Result, makeBool(C, IsCtorTemplate));
}

bool is_concept(APValue &Result, ASTContext &C, MetaActions &Meta,
                EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsConcept = false;
  if (RV.isReflectedTemplate())
    IsConcept = isa<ConceptDecl>(RV.getReflectedTemplate().getAsTemplateDecl());

  return SetAndSucceed(Result, makeBool(C, IsConcept));
}

bool is_structured_binding(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    result = isa<BindingDecl>(RV.getReflectedDecl());

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_value(APValue &Result, ASTContext &C, MetaActions &Meta,
              EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
              QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
              Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedValue()));
}

bool is_object(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsObject = RV.isReflectedObject();
  if (RV.isReflectedDecl())
    IsObject = isa<TemplateParamObjectDecl>(RV.getReflectedDecl());

  return SetAndSucceed(Result, makeBool(C, IsObject));
}

bool has_template_arguments(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    bool result = isTemplateSpecialization(QT);
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Declaration: {
    bool result = false;

    Decl *D = RV.getReflectedDecl();
    if (auto *FD = dyn_cast<FunctionDecl>(D))
      result = (FD->getTemplateSpecializationArgs() != nullptr);
    else if (auto *VTSD = dyn_cast<VarTemplateSpecializationDecl>(D))
      result = VTSD->getTemplateArgs().size() > 0;

    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  }
  llvm_unreachable("unknown reflection kind");
}

bool has_default_member_initializer(APValue &Result, ASTContext &C,
                                    MetaActions &Meta, EvalFn Evaluator,
                                    DiagFn Diagnoser, bool AllowInjection,
                                    QualType ResultTy, SourceRange Range,
                                    ArrayRef<Expr *> Args,
                                    Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool HasInitializer = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl()))
      HasInitializer = FD->hasInClassInitializer();

  return SetAndSucceed(Result, makeBool(C, HasInitializer));
}

bool is_conversion_function(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsConversion = false;
  if (RV.isReflectedDecl())
    IsConversion = isa<CXXConversionDecl>(RV.getReflectedDecl());

  return SetAndSucceed(Result, makeBool(C, IsConversion));
}

bool is_operator_function(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsOperator = false;
  if (RV.isReflectedDecl()) {
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      IsOperator = (FD->getOverloadedOperator() != OO_None);
  } else if (RV.isReflectedFunctionDeclSpec()) {
    FunctionDeclSpec *FDS = RV.getReflectedFunctionDeclSpec();
    if (FDS->NameOperator != OO_None)
      IsOperator = true;
    else if (FunctionDecl *FD = FDS->Source->getAsFunction())
      IsOperator = (FD->getOverloadedOperator() != OO_None);
  }

  return SetAndSucceed(Result, makeBool(C, IsOperator));
}

bool is_literal_operator(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsLiteralOperator = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      IsLiteralOperator = FD->getDeclName().getNameKind() ==
                          DeclarationName::CXXLiteralOperatorName;

  return SetAndSucceed(Result, makeBool(C, IsLiteralOperator));
}

bool is_constructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::Template:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  case ReflectionKind::Declaration: {
    bool result = isa<CXXConstructorDecl>(RV.getReflectedDecl());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  llvm_unreachable("invalid reflection type");
}

bool is_default_constructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *CtorD = dyn_cast<CXXConstructorDecl>(RV.getReflectedDecl()))
      result = CtorD->isDefaultConstructor();

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_copy_constructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *CtorD = dyn_cast<CXXConstructorDecl>(RV.getReflectedDecl()))
      result = CtorD->isCopyConstructor();

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_move_constructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *CtorD = dyn_cast<CXXConstructorDecl>(RV.getReflectedDecl()))
      result = CtorD->isMoveConstructor();

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_assignment(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      result = (FD->getOverloadedOperator() == OO_Equal);

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_copy_assignment(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *MD = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl()))
      result = MD->isCopyAssignmentOperator();

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_move_assignment(APValue &Result, ASTContext &C, MetaActions &Meta,
                        EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                        QualType ResultTy, SourceRange Range,
                        ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedDecl())
    if (auto *MD = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl()))
      result = MD->isMoveAssignmentOperator();

  return SetAndSucceed(Result, makeBool(C, result));
}

bool is_destructor(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  case ReflectionKind::Declaration: {
    bool result = isa<CXXDestructorDecl>(RV.getReflectedDecl());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  llvm_unreachable("invalid reflection type");
}

bool is_special_member_function(APValue &Result, ASTContext &C,
                                MetaActions &Meta, EvalFn Evaluator,
                                DiagFn Diagnoser, bool AllowInjection,
                                QualType ResultTy, SourceRange Range,
                                ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  case ReflectionKind::Declaration: {
    bool IsSpecial = false;
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl()))
      IsSpecial = isSpecialMember(FD);

    return SetAndSucceed(Result, makeBool(C, IsSpecial));
  }
  case ReflectionKind::Template: {
    bool result = false;
    TemplateDecl *TDecl = RV.getReflectedTemplate().getAsTemplateDecl();
    if (auto *FTD = dyn_cast<FunctionTemplateDecl>(TDecl))
      result = isSpecialMember(FTD->getTemplatedDecl());
    return SetAndSucceed(Result, makeBool(C, result));
  }
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }
  llvm_unreachable("invalid reflection type");
}

bool is_user_provided(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsUserProvided = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl())) {
      FD = cast<FunctionDecl>(FD->getFirstDecl());
      IsUserProvided = !(FD->isImplicit() || FD->isDeleted() ||
                         FD->isDefaulted());
    }

  return SetAndSucceed(Result, makeBool(C, IsUserProvided));
}

bool is_user_declared(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool IsUserDeclared = false;
  if (RV.isReflectedDecl())
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl())) {
      FD = cast<FunctionDecl>(FD->getFirstDecl());
      IsUserDeclared = !(FD->isImplicit());
    }

  return SetAndSucceed(Result, makeBool(C, IsUserDeclared));
}

// P4340/P4341 ext: normalize, in place, the value 'V' of the object of type
// 'T' that the glvalue 'Obj' designates, while the evaluation that produced
// that object is still live: every subobject of a class type with a
// user-provided 'operator template' is run through it, and replaced with the
// value of the object it returns. Only subobjects whose types call for it
// (HasUserProvidedOperatorTemplateSubobject) are visited. This has to happen
// before the value is checked as a constant expression: a subobject's value
// can refer to transient allocations (e.g. a long std::string's buffer),
// which only its customization knows how to persist. Returns 'true' on
// error. If 'TopObj' is nonnull and 'T' itself is customized, it receives the
// lvalue designating the returned object.
static bool normalizeLiveValue(ASTContext &C, MetaActions &Meta,
                               EvalFn Evaluator, QualType T, Expr *Obj,
                               APValue &V, SourceLocation Loc,
                               bool IsSubobject, APValue *TopObj = nullptr) {
  if (!Meta.HasUserProvidedOperatorTemplateSubobject(T))
    return false;

  Qualifiers Quals = T.getQualifiers();
  if (const ConstantArrayType *CAT = C.getAsConstantArrayType(T)) {
    if (!V.isArray())
      return false;
    QualType ElemTy = CAT->getElementType();
    Expr *Decayed = ImplicitCastExpr::Create(
        C, C.getPointerType(ElemTy), CK_ArrayToPointerDecay, Obj, nullptr,
        VK_PRValue, FPOptionsOverride());
    auto Element = [&](unsigned I) -> Expr * {
      llvm::APInt Idx(C.getTypeSize(C.getSizeType()), I);
      Expr *IdxE = IntegerLiteral::Create(C, Idx, C.getSizeType(), Loc);
      return new (C) ArraySubscriptExpr(Decayed, IdxE, ElemTy, VK_LValue,
                                        OK_Ordinary, Loc);
    };
    unsigned N = V.getArrayInitializedElts();
    for (unsigned I = 0; I != N; ++I)
      if (normalizeLiveValue(C, Meta, Evaluator, ElemTy, Element(I),
                             V.getArrayInitializedElt(I), Loc, true))
        return true;
    // The filler stands for the remaining elements, which all have its value.
    if (V.hasArrayFiller() && N < V.getArraySize())
      if (normalizeLiveValue(C, Meta, Evaluator, ElemTy, Element(N),
                             V.getArrayFiller(), Loc, true))
        return true;
    return false;
  }

  CXXRecordDecl *RD = T->getAsCXXRecordDecl();
  if (!RD)
    return false;

  // A customized type: run the object through its customization point.
  if (RD->hasReflectConstant() && !RD->hasDeletedReflectConstant()) {
    bool Error = false;
    if (Expr *Call = Meta.SynthesizeOperatorTemplateCall(T, Obj, Loc, Error)) {
      APValue First, Returned, Value;
      if (!Evaluator(First, Call, true) ||
          Meta.CompleteOperatorTemplateCall(T, First, IsSubobject, Loc,
                                            Returned, Value))
        return true;
      V = std::move(Value);
      if (TopObj)
        *TopObj = std::move(Returned);
      return false;
    }
    if (Error)
      return true;
    // Defaulted: normalize the subobjects (one of which must call for it).
  }

  if (V.isStruct()) {
    unsigned I = 0;
    for (const CXXBaseSpecifier &BS : RD->bases()) {
      if (I >= V.getStructNumBases())
        break;
      QualType BaseTy = C.getQualifiedType(BS.getType().getUnqualifiedType(),
                                           Quals);
      CXXCastPath Path;
      Path.push_back(const_cast<CXXBaseSpecifier *>(&BS));
      Expr *Base = ImplicitCastExpr::Create(C, BaseTy,
                                            CK_UncheckedDerivedToBase, Obj,
                                            &Path, VK_LValue,
                                            FPOptionsOverride());
      if (normalizeLiveValue(C, Meta, Evaluator, BaseTy, Base,
                             V.getStructBase(I), Loc, true))
        return true;
      ++I;
    }
    I = 0;
    for (FieldDecl *FD : RD->fields()) {
      if (I >= V.getStructNumFields())
        break;
      if (!FD->getType()->isReferenceType()) {
        QualType FieldTy = C.getQualifiedType(FD->getType(), Quals);
        Expr *Member = MemberExpr::CreateImplicit(
            C, Obj, /*IsArrow=*/false, FD, FieldTy, VK_LValue, OK_Ordinary);
        if (normalizeLiveValue(C, Meta, Evaluator, FieldTy, Member,
                               V.getStructField(I), Loc, true))
          return true;
      }
      ++I;
    }
    return false;
  }

  if (V.isUnion()) {
    FieldDecl *FD = const_cast<FieldDecl *>(V.getUnionField());
    if (!FD || FD->getType()->isReferenceType())
      return false;
    QualType FieldTy = C.getQualifiedType(FD->getType(), Quals);
    Expr *Member = MemberExpr::CreateImplicit(C, Obj, /*IsArrow=*/false, FD,
                                              FieldTy, VK_LValue, OK_Ordinary);
    return normalizeLiveValue(C, Meta, Evaluator, FieldTy, Member,
                              V.getUnionValue(), Loc, true);
  }

  return false;
}

bool reflect_result(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue ArgTy;
  if (!Evaluator(ArgTy, Args[0], true))
    return true;
  assert(ArgTy.isReflectedType());
  bool IsLValue = isa<ReferenceType>(ArgTy.getReflectedType());

  if (!IsLValue && !ArgTy.getReflectedType()->isStructuralType())
    return Diagnoser(Range.getBegin(), diag::metafn_value_not_structural_type)
        << ArgTy.getReflectedType() << Range;

  // (Outside of any call, e.g. for an annotation or a template argument, the
  // range is empty: point at the argument instead.)
  SourceLocation Loc = Range.getBegin().isValid() ? Range.getBegin()
                                                  : Args[1]->getExprLoc();

  APValue Arg;
  bool NormalizedLive = false;
  if (!IsLValue && Args[1]->isGLValue() && C.getLangOpts().CPlusPlus29 &&
      Meta.HasUserProvidedOperatorTemplateSubobject(
          ArgTy.getReflectedType())) {
    // P4340/P4341 ext: the value has subobjects with user-provided
    // customizations, which can refer to transient allocations (e.g. a
    // std::string member). Normalize those while the argument object is
    // still alive, before checking the value as a constant expression.
    APValue ObjLV;
    if (!Evaluator(ObjLV, Args[1], false))
      return true;
    Expr *Obj = ConstantExpr::Create(
        C,
        new (C) OpaqueValueExpr(Loc, Args[1]->getType(), VK_LValue), ObjLV);

    // Read the value without checking it: the customized subobjects are
    // about to be replaced.
    if (!Evaluator(Arg, Obj, CXXMetafunctionExpr::ReadWithoutChecking))
      return true;

    APValue TopObj;
    if (normalizeLiveValue(C, Meta, Evaluator, Args[1]->getType(), Obj, Arg,
                           Loc, /*IsSubobject=*/false, &TopObj))
      return true;

    // A type with a user-provided customization: the result designates the
    // object it returned.
    if (TopObj.isLValue())
      return SetAndSucceed(Result, TopObj.Lift(QualType{}));
    NormalizedLive = true;
  } else if (!Evaluator(Arg, Args[1], !IsLValue)) {
    return true;
  }

  // Construct an expression whose result is 'Arg', and evaluate it to check if
  // it's an allowed result of a constant template argument.
  //
  // This is just a hack to get 'CheckConstantExpression' in ExprConstant.cpp
  // called on 'Arg', to diagnose cases like string literals and temporaries
  // that aren't allowed in template arguments.
  //
  // The expression is constructed in three layers:
  // - A ConstantExpr to hold 'Arg'
  // - An OpaqueValueExpr to act as the ConstantExpr's subexpression (we can
  //   otherwise ICE when e.g., checking source location of the ConstantExpr)
  // - An OpaqueValueExpr wrapper around the ConstantExpr to prevent
  //   EvaluateAsConstantExpr from grabbing 'Arg' and short-circuiting the
  //   evaluation (and, more imporantly, the result validation).
  Expr *OVE = new (C) OpaqueValueExpr(Loc, Args[1]->getType(),
                                      IsLValue ? VK_LValue : VK_PRValue);
  {
    Expr *CE = ConstantExpr::Create(C, OVE, Arg);
    OVE = new (C) OpaqueValueExpr(Loc, Args[1]->getType(),
                                  CE->getValueKind(), OK_Ordinary, CE);
  }
  {
    Expr::EvalResult Discarded;
    SmallVector<PartialDiagnosticAt, 4> Notes;
    Discarded.Diag = &Notes;

    // A value of class type is also required to have constant destruction --
    // except when its customized subobjects were normalized above: those now
    // share the storage of the objects their customizations returned (e.g.
    // the persisted buffer of a std::string), which the template parameter
    // object designates but doesn't own (and, having static storage
    // duration, never destroys).
    ConstantExprKind CEKind =
        (OVE->getType()->isRecordType() && !IsLValue && !NormalizedLive)
            ? ConstantExprKind::ClassTemplateArgument
            : ConstantExprKind::NonClassTemplateArgument;
    if (!OVE->EvaluateAsConstantExpr(Discarded, C, CEKind)) {
      Diagnoser(Loc, diag::metafn_result_not_representable)
          << (IsLValue ? 1 : 0) << Range;
      for (PartialDiagnosticAt &Note : Notes)
        Diagnoser(Note.first, Note.second.getDiagID()) = Note.second;
      return true;
    }
  }

  // If this is an lvalue to a function, promote the result to reflect
  // the declaration.
  if (OVE->getType()->isFunctionType() && Arg.isLValue() &&
      Arg.getLValueOffset().isZero())
    if (!Arg.hasLValuePath() || Arg.getLValuePath().size() == 0)
      if (APValue::LValueBase LVBase = Arg.getLValueBase();
          LVBase.is<const ValueDecl *>())
        return SetAndSucceed(
            Result,
            makeReflection(
                const_cast<ValueDecl *>(LVBase.get<const ValueDecl *>())));

  QualType ReflTy = ArgTy.getReflectedType();
  if (IsLValue)
    return SetAndSucceed(Result, Arg.Lift(ReflTy));
  return liftAsTemplateArgument(Result, C, Meta, ReflTy, Arg, Range.getBegin());
}

bool data_member_spec(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue Scratch;
  size_t ArgIdx = 0;

  // Extract the data member type.
  if (!Evaluator(Scratch, Args[ArgIdx++], true) || !Scratch.isReflectedType())
    return true;
  QualType MemberTy = Scratch.getReflectedType();

  // Evaluate whether a member name was provided.
  std::optional<std::string> Name;
  if (!Evaluator(Scratch, Args[ArgIdx++], true))
    return true;

  // Evaluate the given name. Miserably inefficient, but gets the job done.
  if (static_cast<bool>(Scratch.getInt().getExtValue())) {
    // Evaluate 'name' length.
    if (!Evaluator(Scratch, Args[ArgIdx++], true))
      return true;
    size_t nameLen = Scratch.getInt().getExtValue();
    Name.emplace(nameLen, '\0');

    // Evaluate the character type.
    if (!Evaluator(Scratch, Args[ArgIdx++], true))
      return true;
    QualType CharTy = Scratch.getReflectedType();

    // Evaluate the data contents.
    for (uint64_t k = 0; k < nameLen; ++k) {
      llvm::APInt Idx(C.getTypeSize(C.getSizeType()), k, false);
      Expr *Synthesized = IntegerLiteral::Create(C, Idx, C.getSizeType(),
                                                 Args[ArgIdx]->getExprLoc());

      Synthesized = new (C) ArraySubscriptExpr(Args[ArgIdx], Synthesized,
                                               CharTy, VK_LValue, OK_Ordinary,
                                               Range.getBegin());
      if (Synthesized->isValueDependent() || Synthesized->isTypeDependent())
        return true;

      if (!Evaluator(Scratch, Synthesized, true))
        return true;

      (*Name)[k] = static_cast<char>(Scratch.getInt().getExtValue());
    }
    ArgIdx++;
  } else {
    ArgIdx += 3;
  }

  // Validate the name as an identifier.
  if (Name) {
    Lexer Lex(Range.getBegin(), C.getLangOpts(), Name->data(), Name->data(),
              Name->data() + Name->size(), false);
    if (!Lex.validateIdentifier(*Name))
      return Diagnoser(Range.getBegin(), diag::metafn_name_invalid_identifier)
          << *Name << Range;
  }

  // Evaluate whether an alignment was provided.
  std::optional<size_t> Alignment;
  if (!Evaluator(Scratch, Args[ArgIdx++], true))
    return true;

  if (static_cast<bool>(Scratch.getInt().getExtValue())) {
    // Evaluate 'alignment' value.
    if (!Evaluator(Scratch, Args[ArgIdx], true))
      return true;
    int alignment = Scratch.getInt().getExtValue();

    if (alignment < 0)
      return true;
    Alignment = static_cast<size_t>(alignment);
  }
  ArgIdx++;

  // Evaluate whether a bit width was provided.
  std::optional<size_t> BitWidth;
  if (!Evaluator(Scratch, Args[ArgIdx++], true))
    return true;

  if (static_cast<bool>(Scratch.getInt().getExtValue())) {
    // Evaluate 'width' value.
    if (!Evaluator(Scratch, Args[ArgIdx], true))
      return true;
    int width = Scratch.getInt().getExtValue();

    if (width < 0)
      return true;
    BitWidth = static_cast<size_t>(width);
  }
  ArgIdx++;

  // Evaluate whether the "no_unique_address" attribute should apply.
  if (!Evaluator(Scratch, Args[ArgIdx++], true))
    return true;
  bool NoUniqueAddress = Scratch.getInt().getBoolValue();
  ArgIdx++;

  TagDataMemberSpec *TDMS = new (C) TagDataMemberSpec {
    MemberTy, Name, Alignment, BitWidth, NoUniqueAddress
  };
  return SetAndSucceed(Result, makeReflection(TDMS));
}

bool define_aggregate(APValue &Result, ASTContext &C, MetaActions &Meta,
                      EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                      QualType ResultTy, SourceRange Range,
                      ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue Scratch;
  if (!Evaluator(Scratch, Args[0], true))
    return true;
  if (!Scratch.isReflectedType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a class type",
                                  DescriptionOf(Scratch));

  QualType ToComplete = Scratch.getReflectedType();
  if (!ToComplete->isRecordType())
    return DiagnoseReflectionKind(Diagnoser, Range, "a class type",
                                  DescriptionOf(Scratch));

  // Evaluate the number of members provided.
  if (!Evaluator(Scratch, Args[1], true))
    return true;
  size_t NumMembers = static_cast<size_t>(Scratch.getInt().getExtValue());

  SmallVector<TagDataMemberSpec *, 4> MemberSpecs;
  llvm::FoldingSetNodeID ID;
  llvm::StringSet<> MemberNames;
  for (size_t k = 0; k < NumMembers; ++k) {
    // Extract the reflection from the list of member specs.
    llvm::APInt Idx(C.getTypeSize(C.getSizeType()), k, false);
    Expr *Synthesized = IntegerLiteral::Create(C, Idx, C.getSizeType(),
                                               Args[2]->getExprLoc());

    Synthesized = new (C) ArraySubscriptExpr(Args[2], Synthesized, C.MetaInfoTy,
                                             VK_LValue, OK_Ordinary,
                                             Range.getBegin());
    if (Synthesized->isValueDependent() || Synthesized->isTypeDependent())
      return true;

    if (!Evaluator(Scratch, Synthesized, true))
      return true;
    if (!Scratch.isReflectedDataMemberSpec())
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a description of a data member",
                                    DescriptionOf(Scratch));
    MemberSpecs.push_back(Scratch.getReflectedDataMemberSpec());
    Scratch.Profile(ID);

    if (MemberSpecs.back()->Name &&
        !MemberNames.insert(*MemberSpecs.back()->Name).second)
      return Diagnoser(Range.getBegin(), diag::metafn_duplicate_member_names)
          << *MemberSpecs.back()->Name << Range;
  }
  unsigned MemberSpecHash = ID.ComputeHash();

  CXXRecordDecl *IncompleteDecl;
  {
    NamedDecl *ND;
    if (!ToComplete->isIncompleteType(&ND)) {
      // NOTE: Uncomment following lines for 'define_aggregate' idempotency.
      /*unsigned PriorHash;
      if (C.checkClassMemberSpecHash(ToComplete, PriorHash) &&
          MemberSpecHash == PriorHash)
        return SetAndSucceed(Result, makeReflection(ToComplete));
      else*/
        return Diagnoser(Range.getBegin(), diag::metafn_already_complete_type)
          << ToComplete << Range;
    }
    IncompleteDecl = cast<CXXRecordDecl>(ND);
  }

  if (!AllowInjection)
    return Diagnoser(Range.getBegin(),
                     diag::metafn_injected_decl_non_plainly_consteval);

  CXXRecordDecl *Definition = Meta.DefineAggregate(IncompleteDecl, MemberSpecs,
                                                   ContainingDecl,
                                                   Range.getBegin());
  if (!Definition)
    return true;

  C.recordClassMemberSpecHash(ToComplete, MemberSpecHash);
  return SetAndSucceed(Result, makeReflection(ToComplete));
}

bool offset_of(APValue &Result, ASTContext &C, MetaActions &Meta,
               EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
               QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
               Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[1], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a non-static data member",
                                  DescriptionOf(RV));
  case ReflectionKind::Declaration: {
    if (const FieldDecl *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl())) {
      size_t Offset = getBitOffsetOfField(C, FD) / C.getTypeSize(C.CharTy);
      return SetAndSucceed(Result, APValue(C.MakeIntValue(Offset, ResultTy)));
    }
    return DiagnoseReflectionKind(Diagnoser, Range, "a non-static data member",
                                  DescriptionOf(RV));
  }
  case ReflectionKind::BaseSpecifier: {
    CXXBaseSpecifier *Base = RV.getReflectedBaseSpecifier();
    if (Base->isVirtual() && Base->getDerived()->isAbstract())
      return Diagnoser(Range.getBegin(),
                       diag::metafn_offset_virtual_base_of_abstract)
          << Range;

    size_t Offset = getOffsetOfBase(C, Base);
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Offset, ResultTy)));
  }
  }
  llvm_unreachable("unknown reflection kind");
}

bool size_of(APValue &Result, ASTContext &C, MetaActions &Meta,
             EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
             QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
             Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.getSizeType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();

    NamedDecl *typeDecl = findTypeDecl(RV.getReflectedType());
    if (typeDecl)
      Meta.EnsureInstantiated(typeDecl, Range);

    if (QT->isIncompleteType())
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
          << 4 << 0 << Range;

    size_t Sz = C.getTypeSizeInChars(QT).getQuantity();
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    QualType QT = RV.getTypeOfReflectedResult(C);
    size_t Sz = C.getTypeSizeInChars(QT).getQuantity();
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::Declaration: {
    ValueDecl *VD = RV.getReflectedDecl();
    size_t Sz = C.getTypeSizeInChars(VD->getType()).getQuantity();
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::DataMemberSpec: {
    TagDataMemberSpec *TDMS = RV.getReflectedDataMemberSpec();
    size_t Sz = C.getTypeSizeInChars(TDMS->Ty).getQuantity();
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::Null:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 3 << DescriptionOf(RV);
  }
  llvm_unreachable("unknown reflection kind");
}

bool bit_offset_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());

  APValue RV;
  if (!Evaluator(RV, Args[1], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a non-static data member",
                                  DescriptionOf(RV));
  case ReflectionKind::Declaration: {
    if (FieldDecl *FD = dyn_cast<FieldDecl>(RV.getReflectedDecl())) {
      size_t Offset = getBitOffsetOfField(C, FD) % C.getTypeSize(C.CharTy);
      return SetAndSucceed(Result, APValue(C.MakeIntValue(Offset, ResultTy)));
    }
    return DiagnoseReflectionKind(Diagnoser, Range, "a non-static data member",
                                  DescriptionOf(RV));
  }
  case ReflectionKind::BaseSpecifier:
    return SetAndSucceed(Result, APValue(C.MakeIntValue(0, ResultTy)));
  }
  llvm_unreachable("unknown reflection kind");
}

bool bit_size_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.getSizeType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();

    NamedDecl *typeDecl = findTypeDecl(RV.getReflectedType());
    if (typeDecl)
      Meta.EnsureInstantiated(typeDecl, Range);

    if (QT->isIncompleteType())
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
          << 4 << 0 << Range;

    size_t Sz = C.getTypeSize(QT);
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    size_t Sz = C.getTypeSize(RV.getTypeOfReflectedResult(C));
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::Declaration: {
    const ValueDecl *VD = cast<ValueDecl>(RV.getReflectedDecl());
    size_t Sz = C.getTypeSize(VD->getType());

    if (const FieldDecl *FD = dyn_cast<const FieldDecl>(VD))
      if (FD->isBitField())
        Sz = FD->getBitWidthValue();

    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }
  case ReflectionKind::DataMemberSpec: {
    TagDataMemberSpec *TDMS = RV.getReflectedDataMemberSpec();

    size_t Sz = TDMS->BitWidth.value_or(C.getTypeSize(TDMS->Ty));
    return SetAndSucceed(Result, APValue(C.MakeIntValue(Sz, C.getSizeType())));
  }

  case ReflectionKind::Null:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 3 << DescriptionOf(RV);
  }
  llvm_unreachable("unknown reflection kind");
}

bool alignment_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                  EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                  QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                  Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.getSizeType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    QualType QT = RV.getReflectedType();
    if (QT->isIncompleteType())
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
          << 3 << 0 << Range;

    size_t Align = C.getTypeAlignInChars(QT).getQuantity();
    return SetAndSucceed(Result,
                         APValue(C.MakeIntValue(Align, C.getSizeType())));
  }
  case ReflectionKind::Object:
  case ReflectionKind::Value: {
    QualType QT = RV.getTypeOfReflectedResult(C);
    size_t Align = C.getTypeAlignInChars(QT).getQuantity();
    return SetAndSucceed(Result,
                         APValue(C.MakeIntValue(Align, C.getSizeType())));
  }
  case ReflectionKind::Declaration: {
    const ValueDecl *VD = cast<ValueDecl>(RV.getReflectedDecl());

    if (const FieldDecl *FD = dyn_cast<const FieldDecl>(VD)) {
      if (FD->isBitField())
        return true;
    }
    size_t Align = C.getDeclAlign(VD, false).getQuantity();

    return SetAndSucceed(Result,
                         APValue(C.MakeIntValue(Align, C.getSizeType())));
  }
  case ReflectionKind::DataMemberSpec: {
    TagDataMemberSpec *TDMS = RV.getReflectedDataMemberSpec();
    if (TDMS->BitWidth)
      return true;

    size_t Align = TDMS->Alignment.value_or(
          C.getTypeAlignInChars(TDMS->Ty).getQuantity());

    return SetAndSucceed(Result,
                         APValue(C.MakeIntValue(Align, C.getSizeType())));
  }
  case ReflectionKind::Null:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 4 << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

bool get_ith_parameter_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  APValue Idx;
  if (!Evaluator(Idx, Args[2], true))
    return true;
  size_t idx = Idx.getInt().getExtValue();

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    if (auto FT = dyn_cast<FunctionProtoType>(RV.getReflectedType())) {
      unsigned numParams = FT->getNumParams();
      if (idx >= numParams)
        return SetAndSucceed(Result, Sentinel);

      return SetAndSucceed(Result, makeReflection(FT->getParamType(idx)));
    }
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
        << 2 << 2 << Range;
  }
  case ReflectionKind::Declaration: {
    if (auto FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl())) {
      unsigned numParams = FD->getNumParams();
      if (idx >= numParams)
        return SetAndSucceed(Result, Sentinel);

      return SetAndSucceed(Result, makeReflection(FD->getParamDecl(idx)));
    }
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
          << 5 << DescriptionOf(RV) << Range;
  }
  case ReflectionKind::Null:
  case ReflectionKind::Template:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return true;
  }
  return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
      << 5 << DescriptionOf(RV) << Range;
}

bool has_ellipsis_parameter(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
      << 5 << DescriptionOf(RV) << Range;
  case ReflectionKind::Type:
    if (auto *FPT = dyn_cast<FunctionProtoType>(RV.getReflectedType())) {
      bool HasEllipsis = FPT->isVariadic();
      return SetAndSucceed(Result, makeBool(C, HasEllipsis));
    }
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
        << 2 << 2;
  case ReflectionKind::Declaration: {
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl())) {
      bool HasEllipsis = FD->getEllipsisLoc().isValid();
      return SetAndSucceed(Result, makeBool(C, HasEllipsis));
    }
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
      << 5 << DescriptionOf(RV) << Range;
  }
  }
  llvm_unreachable("unknown reflection kind");
}

bool has_default_argument(APValue &Result, ASTContext &C, MetaActions &Meta,
                          EvalFn Evaluator, DiagFn Diagnoser,
                          bool AllowInjection, QualType ResultTy,
                          SourceRange Range, ArrayRef<Expr *> Args,
                          Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Parameter: {
    ParmVarDecl *PVD = getMostRecentParmVarDecl(RV.getReflectedParameter());
    return SetAndSucceed(Result, makeBool(C, PVD->hasDefaultArg()));
  }
  case ReflectionKind::Declaration:
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return DiagnoseReflectionKind(Diagnoser, Range, "a function parameter",
                                  DescriptionOf(RV));
  }
  llvm_unreachable("unknown reflection kind");
}

// The default argument has_default_argument finds, as an expression: what an
// omitted argument is (bound where it was written, evaluated where used).
bool default_argument_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  if (!RV.isReflection() || RV.getReflectionKind() != ReflectionKind::Parameter)
    return DiagnoseReflectionKind(Diagnoser, Range, "a function parameter",
                                  DescriptionOf(RV));
  ParmVarDecl *PVD = getMostRecentParmVarDecl(RV.getReflectedParameter());
  if (!PVD->hasDefaultArg())
    return DiagnoseReflectionKind(Diagnoser, Range,
                                  "a parameter with a default argument");
  if (PVD->hasUnparsedDefaultArg())
    return DiagnoseNotYetKnown(Diagnoser, Range, NYK_DefaultArgument, PVD,
                               NYK_UnparsedDefaultArgument);
  Expr *E = Meta.DefaultArgument(PVD, Range.getBegin());
  if (!E)
    return true;
  return SetAndSucceed(Result, APValue(ReflectionKind::Expression, E));
}

bool is_explicit_object_parameter(APValue &Result, ASTContext &C,
                                  MetaActions &Meta, EvalFn Evaluator,
                                  DiagFn Diagnoser, bool AllowInjection,
                                  QualType ResultTy, SourceRange Range,
                                  ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  bool result = false;
  if (RV.isReflectedParameter())
    result = RV.getReflectedParameter()->isExplicitObjectParameter();
  return SetAndSucceed(Result, makeBool(C, result));
}

// object_parameter_of(r): the explicit object parameter of an explicit object
// member function, or the (synthesized) implicit object parameter of an
// implicit object member function. Static member functions, constructors, and
// destructors have no object parameter.
bool object_parameter_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  static constexpr StringRef Expected =
      "a non-static member function other than a constructor or destructor";

  CXXMethodDecl *MD = nullptr;
  if (RV.isReflectedDecl())
    MD = dyn_cast<CXXMethodDecl>(RV.getReflectedDecl());
  if (!MD || MD->isStatic() || isa<CXXConstructorDecl, CXXDestructorDecl>(MD))
    return DiagnoseReflectionKind(Diagnoser, Range, Expected,
                                  DescriptionOf(RV));

  if (MD->isExplicitObjectMemberFunction())
    return SetAndSucceed(Result, makeReflection(MD->getParamDecl(0)));
  return SetAndSucceed(Result,
                       makeReflection(C.getImplicitObjectParameter(MD)));
}

bool is_function_parameter(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedParameter()));
}

bool return_type_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    if (auto *FPT = dyn_cast<FunctionProtoType>(RV.getReflectedType())) {
      if (FPT->getReturnType()->isUndeducedType())
        return Diagnoser(Range.getBegin(), diag::metafn_undeduced_return_type)
               << 1 << QualType(FPT, 0) << Range;
      QualType QT =
          desugarType(FPT->getReturnType(), /*UnwrapAliases=*/ true,
                      /*DropCV=*/false, /*DropRefs=*/false);
      return SetAndSucceed(Result, makeReflection(QT));
    }

    return Diagnoser(Range.getBegin(), diag::metafn_cannot_introspect_type)
        << 3 << 2 << Range;
  }
  case ReflectionKind::Declaration:
    if (auto *FD = dyn_cast<FunctionDecl>(RV.getReflectedDecl());
        FD && !isa<CXXConstructorDecl>(FD) && !isa<CXXDestructorDecl>(FD)) {
      // E.g. the enclosing 'auto' function, asked from inside its own body
      // (macro_expansion_context() in an expression macro).
      if (hasUndeducedReturnType(Meta, FD, Range.getBegin()))
        return Diagnoser(Range.getBegin(), diag::metafn_undeduced_return_type)
               << 0 << FD << Range;
      QualType QT =
          desugarType(FD->getReturnType(), /*UnwrapAliases=*/ true,
                      /*DropCV=*/false, /*DropRefs=*/false);
      return SetAndSucceed(Result, makeReflection(QT));
    }
    [[fallthrough]];
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::Namespace:
  case ReflectionKind::EntityProxy:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 6 << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

bool variable_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                 EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                 QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
                 Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  if (!RV.isReflectedParameter())
    return DiagnoseReflectionKind(Diagnoser, Range, "a function parameter",
                                  DescriptionOf(RV));

  ParmVarDecl *PVD = RV.getReflectedParameter();
  // An implicit object parameter declares no variable: in the function body,
  // the object is '*this'.
  if (PVD->isImplicitObjectParameter())
    return DiagnoseReflectionKind(
        Diagnoser, Range,
        "a function parameter other than an implicit object parameter");
  FunctionDecl *FD = cast<FunctionDecl>(PVD->getDeclContext());

  // Resolve to the parameter on the function definition (if there's one),
  // so that subsequent uses see the same ParmVarDecl that the function body
  // refers to. Note: we deliberately don't gate this on Sema's CurContext
  // matching FD — the metafunction may be evaluated long after FD's parsing
  // (e.g. when the function is constexpr-invoked from another scope), at
  // which point Sema's lexical context bears no relation to whether we're
  // "inside" FD.
  if (FunctionDecl *Def = FD->getDefinition())
    PVD = Def->getParamDecl(PVD->getFunctionScopeIndex());

  APValue Var(ReflectionKind::Declaration, PVD);
  return SetAndSucceed(Result, Var);
}

bool get_ith_annotation_of(APValue &Result, ASTContext &C, MetaActions &Meta,
                           EvalFn Evaluator, DiagFn Diagnoser,
                           bool AllowInjection, QualType ResultTy,
                           SourceRange Range, ArrayRef<Expr *> Args,
                           Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  auto findAnnotation = [&](Decl *D, size_t idx, APValue Sentinel) {
    D = D ? D->getMostRecentDecl() : D;

    while (D) {
      auto Annots = D->attrs();
      for (auto It = Annots.begin(); It != Annots.end(); ++It)
        if (isa<CXX26AnnotationAttr>(*It))
          if (idx-- == 0)
            return makeReflection(dyn_cast<CXX26AnnotationAttr>(*It));
      D = D->getPreviousDecl();
    }
    return Sentinel;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue Sentinel;
  if (!Evaluator(Sentinel, Args[1], true))
    return true;
  assert(Sentinel.isReflectedType());

  APValue Idx;
  if (!Evaluator(Idx, Args[2], true))
    return true;
  size_t idx = Idx.getInt().getExtValue();

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    NamedDecl *typeDecl = findTypeDecl(RV.getReflectedType());
    if (typeDecl)
      Meta.EnsureInstantiated(typeDecl, Range);

    return SetAndSucceed(Result, findAnnotation(typeDecl, idx, Sentinel));
  }
  case ReflectionKind::Declaration: {
    ValueDecl *VD = RV.getReflectedDecl();

    return SetAndSucceed(Result, findAnnotation(VD, idx, Sentinel));
  }
  case ReflectionKind::Namespace: {
    Decl *D = RV.getReflectedNamespace();

    return SetAndSucceed(Result, findAnnotation(D, idx, Sentinel));
  }
  case ReflectionKind::EntityProxy: {
    Decl *D = RV.getReflectedEntityProxy()->getIntroducer();

    return SetAndSucceed(Result, findAnnotation(D, idx, Sentinel));
  }
  // Disallow reflecting annotations of unspecialized templates, as they might
  // contain a dependent name.
  case ReflectionKind::Template: /*{
    Decl *D = RV.getReflectedTemplate().getAsTemplateDecl()->getTemplatedDecl();

    return SetAndSucceed(Result, findAnnotation(D, idx, Sentinel));
  }*/
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_query_property)
        << 7 << DescriptionOf(RV) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

bool is_annotation(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  return SetAndSucceed(Result, makeBool(C, RV.isReflectedAnnotation()));
}

bool annotate(APValue &Result, ASTContext &C, MetaActions &Meta,
              EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
              QualType ResultTy, SourceRange Range, ArrayRef<Expr *> Args,
              Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(Args[1]->getType()->isReflectionType());
  assert(ResultTy == C.MetaInfoTy);

  APValue Appertainee;
  if (!Evaluator(Appertainee, Args[0], true))
    return true;

  APValue Value;
  if (!Evaluator(Value, Args[1], true) || !Value.isReflectedValue())
    return true;

  if (!AllowInjection)
    return Diagnoser(Range.getBegin(),
                     diag::metafn_injected_decl_non_plainly_consteval);

  switch (Appertainee.getReflectionKind()) {
  case ReflectionKind::Type: {
    Decl *D = findTypeDecl(Appertainee.getReflectedType());
    if (auto *Annot = Meta.Annotate(D->getMostRecentDecl(), Value,
                                    ContainingDecl, Range.getBegin()))
      return SetAndSucceed(Result, makeReflection(Annot));
    return true;
  }
  case ReflectionKind::Declaration: {
    Decl *D = Appertainee.getReflectedDecl();
    if (!isa<VarDecl, FunctionDecl>(D))
      return true;

    if (auto *Annot = Meta.Annotate(D->getMostRecentDecl(), Value,
                                    ContainingDecl, Range.getBegin()))
      return SetAndSucceed(Result, makeReflection(Annot));
    return true;
  }
  case ReflectionKind::Namespace: {
    Decl *D = Appertainee.getReflectedNamespace();
    if (auto *Annot = Meta.Annotate(D->getMostRecentDecl(), Value,
                                    ContainingDecl, Range.getBegin()))
      return SetAndSucceed(Result, makeReflection(Annot));
    return true;
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Template:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
  case ReflectionKind::EntityProxy:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_annotate)
        << DescriptionOf(Appertainee) << Range;
  }
  llvm_unreachable("unknown reflection kind");
}

bool current_access_context(APValue &Result, ASTContext &C, MetaActions &Meta,
                            EvalFn Evaluator, DiagFn Diagnoser,
                            bool AllowInjection, QualType ResultTy,
                            SourceRange Range, ArrayRef<Expr *> Args,
                            Decl *ContainingDecl) {
  assert(ResultTy == C.MetaInfoTy);
  Decl *Ctx = nullptr;

  StackLocationExpr *SLE = StackLocationExpr::Create(C, SourceRange(), 1);
  if (!Evaluator(Result, SLE, true) || !Result.isReflectedDecl())
    return true;
  else if (Ctx = Result.getReflectedDecl(); !Ctx)
    Ctx = Meta.CurrentCtx();

  if (auto *Ctor = dyn_cast<CXXConstructorDecl>(Ctx);
      Ctor && Ctor->isInheritingConstructor())
    Ctx = cast<Decl>(Ctor->getDeclContext());

  // [meta.reflection.scope]: Within a consteval-block-declaration, the
  // evaluation point is in the scope inhabited by the outermost such
  // declaration (looking through only block scopes and other consteval
  // blocks). Consteval blocks are implemented as immediately-invoked lambdas,
  // so look through the call operators of their closure types. Also look
  // through contexts which don't introduce a scope (e.g., linkage specs).
  while (true) {
    if (auto *MD = dyn_cast<CXXMethodDecl>(Ctx);
        MD && MD->getParent()->isConstevalBlockLambda() &&
        MD->getOverloadedOperator() == OO_Call) {
      Ctx = cast<Decl>(MD->getParent()->getDeclContext());
      continue;
    }
    if (isa<FunctionDecl, RecordDecl, NamespaceDecl, TranslationUnitDecl>(
            Ctx))
      break;
    if (auto *DC = Ctx->getDeclContext())
      Ctx = cast<Decl>(DC);
    else
      break;
  }

  if (auto *RD = dyn_cast<CXXRecordDecl>(Ctx))
    return SetAndSucceed(Result,
                         makeReflection(C.getCanonicalTagType(RD)));
  return SetAndSucceed(Result, makeReflection(Ctx));
}

bool is_accessible(APValue &Result, ASTContext &C, MetaActions &Meta,
                   EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                   QualType ResultTy, SourceRange Range,
                   ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(Args[1]->getType()->isReflectionType());
  assert(Args[2]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  APValue Scratch;
  if (!Evaluator(Scratch, Args[1], true) || !Scratch.isReflection())
    return true;

  bool UnconditionalAccess = false;

  DeclContext *AccessDC = nullptr;
  switch (Scratch.getReflectionKind()) {
  case ReflectionKind::Null:
    UnconditionalAccess = true;
    break;
  case ReflectionKind::Type:
    AccessDC = dyn_cast_or_null<DeclContext>(
        findTypeDecl(Scratch.getReflectedType()));
    if (!AccessDC)
      return true;
    break;
  case ReflectionKind::Namespace:
    AccessDC = dyn_cast<DeclContext>(Scratch.getReflectedNamespace());
    break;
  case ReflectionKind::Declaration:
    AccessDC = dyn_cast<DeclContext>(Scratch.getReflectedDecl());
    break;
  default:
    llvm_unreachable("invalid access context");
  }

  CXXRecordDecl *NamingCls = nullptr;
  if (!Evaluator(Scratch, Args[2], true) || !Scratch.isReflection())
    return true;
  Scratch = MaybeUnproxy(C, Scratch);
  assert(Scratch.isNullReflection() || Scratch.isReflectedType());
  if (Scratch.isReflectedType()) {
    NamingCls = cast<CXXRecordDecl>(findTypeDecl(Scratch.getReflectedType()));

    Meta.EnsureInstantiated(NamingCls, Range);
    NamingCls = NamingCls->getDefinition();

    if (!NamingCls)
      return true;  // TODO(P2996): Diagnostic for naming class.
  }

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  auto validate = [&](Decl *D, CXXRecordDecl *&NamingCls) -> bool {
    auto *DC = dyn_cast<CXXRecordDecl>(D->getNonTransparentDeclContext());
    if (!NamingCls)
      NamingCls = DC;

    // A member declared while its class is still being defined already has a
    // fixed access specifier, and the class's bases are known, so accessibility
    // can be computed. This lets 'members_of' work mid-definition (e.g. from a
    // consteval block injecting members based on those already present).
    return false;
  };

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    NamedDecl *D = findTypeDecl(RV.getReflectedType());
    if (validate(D, NamingCls))
      return true;
    else if (!NamingCls)
      return SetAndSucceed(Result, makeBool(C, true));

    bool Accessible = UnconditionalAccess ||
                      Meta.IsAccessible(D, AccessDC, NamingCls);
    return SetAndSucceed(Result, makeBool(C, Accessible));
  }
  case ReflectionKind::Declaration: {
    ValueDecl *D = RV.getReflectedDecl();
    if (validate(D, NamingCls))
      return true;
    else if (!NamingCls)
      return SetAndSucceed(Result, makeBool(C, true));

    bool Accessible = UnconditionalAccess ||
                      Meta.IsAccessible(RV.getReflectedDecl(), AccessDC,
                                        NamingCls);
    return SetAndSucceed(Result, makeBool(C, Accessible));
  }
  case ReflectionKind::Template: {
    TemplateDecl *D = RV.getReflectedTemplate().getAsTemplateDecl();
    if (validate(D, NamingCls))
      return true;
    else if (!NamingCls)
      return SetAndSucceed(Result, makeBool(C, true));

    bool Accessible = UnconditionalAccess ||
                      Meta.IsAccessible(D, AccessDC, NamingCls);
    return SetAndSucceed(Result, makeBool(C, Accessible));
  }
  case ReflectionKind::EntityProxy: {
    UsingShadowDecl *USD = RV.getReflectedEntityProxy();
    if (validate(USD, NamingCls))
      return true;
    else if (!NamingCls)
      return SetAndSucceed(Result, makeBool(C, true));

    bool Accessible = UnconditionalAccess ||
                      Meta.IsAccessible(USD, AccessDC, NamingCls);
    return SetAndSucceed(Result, makeBool(C, Accessible));
  }
  case ReflectionKind::BaseSpecifier: {
    CXXBaseSpecifier *BaseSpec = RV.getReflectedBaseSpecifier();

    auto *Base = findTypeDecl(BaseSpec->getType());
    assert(Base && "base class has no type declaration?");

    QualType BaseTy = BaseSpec->getType();

    // The base-clause is complete once the class is being defined, so the
    // base's access specifier is known and accessibility can be computed.
    QualType DerivedTy = C.getCanonicalTagType(BaseSpec->getDerived());

    CXXBasePathElement bpe = { BaseSpec, BaseSpec->getDerived(), 0 };
    CXXBasePath path;
    path.push_back(bpe);
    path.Access = BaseSpec->getAccessSpecifier();

    bool Accessible = UnconditionalAccess ||
                      Meta.IsAccessibleBase(BaseTy, DerivedTy, path, AccessDC,
                                            Range.getBegin());
    return SetAndSucceed(Result, makeBool(C, Accessible));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, true));
  }
  llvm_unreachable("invalid reflection type");
}


bool is_access_specified(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(ResultTy == C.BoolTy);

  auto findAccessSpec = [](Decl *D) -> AccessSpecifier {
    DeclContext *DC = D->getDeclContext();
    for (auto I = DC->decls_begin(); *I != D; ++I) {
      assert(I != DC->decls_end());
      if (auto *ASD = dyn_cast<AccessSpecDecl>(*I))
        return ASD->getAccess();
    }
    return AS_none;
  };

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  switch (RV.getReflectionKind()) {
  case ReflectionKind::Type: {
    bool IsSpecified = false;
    if (Decl *D = findTypeDecl(RV.getReflectedType()))
      IsSpecified = findAccessSpec(D) != AS_none;

    return SetAndSucceed(Result, makeBool(C, IsSpecified));
  }
  case ReflectionKind::Declaration: {
    bool IsSpecified = findAccessSpec(RV.getReflectedDecl()) != AS_none;
    return SetAndSucceed(Result, makeBool(C, IsSpecified));
  }
  case ReflectionKind::Template: {
    Decl *D = RV.getReflectedTemplate().getAsTemplateDecl();

    bool IsSpecified = findAccessSpec(D) != AS_none;
    return SetAndSucceed(Result, makeBool(C, IsSpecified));
  }
  case ReflectionKind::EntityProxy: {
    Decl *D = RV.getReflectedEntityProxy()->getIntroducer();

    bool IsSpecified = findAccessSpec(D) != AS_none;
    return SetAndSucceed(Result, makeBool(C, IsSpecified));
  }
  case ReflectionKind::BaseSpecifier: {
    CXXBaseSpecifier *Base = RV.getReflectedBaseSpecifier();
    bool IsSpecified = (Base->getAccessSpecifierAsWritten() != AS_none);
    return SetAndSucceed(Result, makeBool(C, IsSpecified));
  }
  case ReflectionKind::Null:
  case ReflectionKind::Object:
  case ReflectionKind::Value:
  case ReflectionKind::Namespace:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return SetAndSucceed(Result, makeBool(C, false));
  }
  llvm_unreachable("invalid reflection type");
}

bool is_nonstatic_member_function(ValueDecl *FD) {
  if (!FD) {
    return false;
  }

  if (dyn_cast<CXXConstructorDecl>(FD)) {
    return false;
  }

  auto *MD = dyn_cast<CXXMethodDecl>(FD);
  if (!MD) {
    // might be a pointer to member function
    QualType QT = FD->getType();
    // check if the type is a pointer to a member
    if (const MemberPointerType *MPT = QT->getAs<MemberPointerType>()) {
      QualType PT = MPT->getPointeeType();
      // check if the pointee type is a function type
      if (PT->getAs<FunctionProtoType>()) {
        return true;
      }
    }
  } else {
    return !MD->isStatic();
  }

  return false;
}

CXXMethodDecl *getCXXMethodDeclFromDeclRefExpr(DeclRefExpr *DRE,
                                               ASTContext &C) {
  ValueDecl *VD = DRE->getDecl();

  if (auto *MD = dyn_cast<CXXMethodDecl>(VD)) {
    // method declaration
    return MD;
  } else {
    // pointer to non-static method
    // validation was done in is_nonstatic_member_function
    Expr::EvalResult ER;
    if (!DRE->EvaluateAsRValue(ER, C)) {
      return nullptr;
    }

    APValue Result = ER.Val;
    if (!Result.isMemberPointer()) {
      return nullptr;
    }

    const ValueDecl *MemberDecl = Result.getMemberPointerDecl();
    if (const CXXMethodDecl *MethodDecl = dyn_cast<CXXMethodDecl>(MemberDecl)) {
      // get non-const version
      return const_cast<CXXMethodDecl *>(MethodDecl);
    }
  }

  return nullptr;
}

bool reflect_invoke(APValue &Result, ASTContext &C, MetaActions &Meta,
                    EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                    QualType ResultTy, SourceRange Range,
                    ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isReflectionType());
  assert(
      Args[1]->getType()->getPointeeOrArrayElementType()->isReflectionType());
  assert(Args[2]->getType()->isIntegerType());
  assert(
      Args[3]->getType()->getPointeeOrArrayElementType()->isReflectionType());
  assert(Args[4]->getType()->isIntegerType());

  using ReflectionVector = SmallVector<APValue, 4>;
  auto UnpackReflectionsIntoVector = [&](ReflectionVector &Out,
                                         Expr *DataExpr, Expr *SzExpr) -> bool {
    APValue Scratch;
    if (!Evaluator(Scratch, SzExpr, true))
      return false;

    size_t nArgs = Scratch.getInt().getExtValue();
    Out.reserve(nArgs);
    for (uint64_t k = 0; k < nArgs; ++k) {
      llvm::APInt Idx(C.getTypeSize(C.getSizeType()), k, false);
      Expr *Synthesized = IntegerLiteral::Create(C, Idx, C.getSizeType(),
                                                 DataExpr->getExprLoc());

      Synthesized = new (C) ArraySubscriptExpr(DataExpr, Synthesized,
                                               C.MetaInfoTy, VK_LValue,
                                               OK_Ordinary, Range.getBegin());

      if (Synthesized->isValueDependent() || Synthesized->isTypeDependent())
        return false;

      if (!Evaluator(Scratch, Synthesized, true) || !Scratch.isReflection())
        return false;
      Scratch = MaybeUnproxy(C, Scratch);
      Out.push_back(Scratch);
    }

    return true;
  };

  APValue FnRefl;
  if (!Evaluator(FnRefl, Args[0], true))
    return true;
  FnRefl = MaybeUnproxy(C, FnRefl);

  SmallVector<TemplateArgument, 4> ExplicitTArgs;
  {
    SmallVector<APValue, 4> Reflections;
    if (!UnpackReflectionsIntoVector(Reflections, Args[1], Args[2]))
      llvm_unreachable("failed to unpack template arguments from vector?");

    if (Reflections.size() > 0 && !FnRefl.isReflectedTemplate())
      return DiagnoseReflectionKind(Diagnoser, Range, "a template",
                                    DescriptionOf(FnRefl));

    SmallVector<TemplateArgument, 4> TArgs;
    for (APValue RV : Reflections) {
      if (!CanActAsTemplateArg(RV))
        return Diagnoser(Range.getBegin(), diag::metafn_cannot_be_arg)
            << DescriptionOf(RV) << 1 << Range;

      TemplateArgument TArg = TArgFromReflection(C, Meta, Evaluator, RV,
                                                 Range.getBegin());
      if (TArg.isNull())
        return true;
      TArgs.push_back(TArg);
    }

    expandTemplateArgPacks(TArgs, ExplicitTArgs);
  }

  SmallVector<Expr *, 4> ArgExprs;
  {
    SmallVector<APValue, 4> Reflections;
    if (!UnpackReflectionsIntoVector(Reflections, Args[3], Args[4]))
      llvm_unreachable("failed to unpack function arguments from vector?");

    for (APValue RV : Reflections) {
      if (RV.isReflectedObject()) {
        Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(),
                                            RV.getTypeOfReflectedResult(C),
                                            VK_LValue);
        Expr *CE = ConstantExpr::Create(C, OVE, RV.getReflectedObject());
        ArgExprs.push_back(CE);
      } else if (RV.isReflectedValue()) {
        Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(),
                                            RV.getTypeOfReflectedResult(C),
                                            VK_PRValue);
        Expr *CE = ConstantExpr::Create(C, OVE, RV.getReflectedValue());
        ArgExprs.push_back(CE);
      } else if (RV.isReflectedDecl()) {
        ValueDecl *D = RV.getReflectedDecl();
        ArgExprs.push_back(
              DeclRefExpr::Create(C, NestedNameSpecifierLoc(), SourceLocation(),
                                  D, false, Range.getBegin(), D->getType(),
                                  VK_LValue, D, nullptr));
      } else {
        return Diagnoser(Range.getBegin(), diag::metafn_cannot_be_arg)
            << DescriptionOf(RV) << 0 << Range;
      }
    }
  }

  Expr *FnRefExpr = nullptr;
  switch (FnRefl.getReflectionKind()) {
  case ReflectionKind::Null:
  case ReflectionKind::Type:
  case ReflectionKind::Namespace:
  case ReflectionKind::BaseSpecifier:
  case ReflectionKind::Parameter:
  case ReflectionKind::DataMemberSpec:
  case ReflectionKind::DeclarationSpec:
  case ReflectionKind::OverloadSet:
  case ReflectionKind::Annotation:
    return Diagnoser(Range.getBegin(), diag::metafn_cannot_invoke)
        << DescriptionOf(FnRefl) << Range;
  case ReflectionKind::Object: {
    Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(),
                                        FnRefl.getTypeOfReflectedResult(C),
                                        VK_LValue);
    FnRefExpr = ConstantExpr::Create(C, OVE, FnRefl.getReflectedObject());
    break;
  }
  case ReflectionKind::Value: {
    Expr *OVE = new (C) OpaqueValueExpr(Range.getBegin(),
                                        FnRefl.getTypeOfReflectedResult(C),
                                        VK_PRValue);
    FnRefExpr = ConstantExpr::Create(C, OVE, FnRefl.getReflectedValue());
    break;
  }
  case ReflectionKind::Declaration: {
    ValueDecl *D = FnRefl.getReflectedDecl();
    Meta.EnsureInstantiated(D, Range);

    FnRefExpr =
          DeclRefExpr::Create(C, NestedNameSpecifierLoc(), SourceLocation(), D,
                              false, Range.getBegin(), D->getType(), VK_LValue,
                              D, nullptr);
    break;
  }
  case ReflectionKind::Template: {
    TemplateDecl *TDecl = FnRefl.getReflectedTemplate().getAsTemplateDecl();
    auto *FTD = dyn_cast<FunctionTemplateDecl>(TDecl);
    if (!FTD) {
      return Diagnoser(Range.getBegin(), diag::metafn_cannot_invoke)
          << DescriptionOf(FnRefl) << Range;
    }

    FunctionDecl *Spec;
    {
      bool exclude_first_arg =
          is_nonstatic_member_function(FTD->getTemplatedDecl()) &&
          ArgExprs.size() > 0;

      SmallVector<TemplateArgument, 4> ExpandedTArgs;
      expandTemplateArgPacks(ExplicitTArgs, ExpandedTArgs);

      ArrayRef ArgView(ArgExprs.begin() + (exclude_first_arg ? 1 : 0),
                       ArgExprs.end());

      Spec = Meta.DeduceSpecialization(FTD, ExpandedTArgs, ArgView,
                                       Range.getBegin());
      if (!Spec)
        return Diagnoser(Range.getBegin(), diag::metafn_no_specialization_found)
            << FTD << Range;

      Meta.EnsureInstantiated(Spec, Range);
    }

    FnRefExpr = DeclRefExpr::Create(C, NestedNameSpecifierLoc(),
                                    SourceLocation(), Spec, false,
                                    Range.getBegin(), Spec->getType(),
                                    VK_LValue, Spec, nullptr);
    break;
  }
  case ReflectionKind::EntityProxy:
    llvm_unreachable("proxies should already have been unwrapped");
  }

  Expr* CallExpr;
  {
    auto *DRE = dyn_cast<DeclRefExpr>(FnRefExpr);
    if (DRE && dyn_cast<CXXConstructorDecl>(DRE->getDecl())) {
      CallExpr = Meta.SynthesizeCallExpr(DRE, ArgExprs);
    } else {
      Expr *FnExpr = FnRefExpr;
      bool handle_member_func =
          DRE && is_nonstatic_member_function(DRE->getDecl());

      if (handle_member_func) {
        if (ArgExprs.size() < 1)
          // need to have object as a first argument
          return Diagnoser(Range.getBegin(),
                           diag::metafn_first_argument_is_not_object)
                 << Range;

        Expr *ObjExpr = ArgExprs[0];
        QualType ObjType = ObjExpr->getType();

        if (ObjType->isPointerType()) {
          ObjType = ObjType->getPointeeType();
          // Convert pointer to rvalue (if needed).
          APValue Val;
          if (!Evaluator(Val, ObjExpr, true))
            return true;

          ObjExpr = new (C) OpaqueValueExpr(Range.getBegin(),
                                            ObjExpr->getType(), VK_PRValue);
          ObjExpr = ConstantExpr::Create(C, ObjExpr, Val);
        }

        if (!ObjType->getAsCXXRecordDecl()) {
          // first argument is not an object
          return Diagnoser(Range.getBegin(),
                           diag::metafn_first_argument_is_not_object)
                 << Range;
        }

        CXXMethodDecl *MD = getCXXMethodDeclFromDeclRefExpr(DRE, C);
        if (!MD) {
          // most likely, non-constexpr pointer to method was passed
          return true;
        }

        APValue ReflMD = makeReflection(MD);
        CXXReflectExpr *ReflMDExpr =
            CXXReflectExpr::Create(C, Range.getBegin(), Range, ReflMD);

        auto ObjClass = ObjType->getAsCXXRecordDecl();
        // check that method belongs to class
        bool IsMethodFromClassOrParent = (MD->getParent() == ObjClass) ||
                                       ObjClass->isDerivedFrom(MD->getParent());
        if (!IsMethodFromClassOrParent) {
          return Diagnoser(Range.getBegin(),
                           diag::metafn_function_is_not_member_of_object)
                 << Range;
        }

        if (MD->getReturnType()->isVoidType()) {
          // void return type is not supported
          return Diagnoser(Range.getBegin(), diag::metafn_function_returns_void)
                 << Range;
        }

        FnExpr = Meta.SynthesizeDirectMemberAccess(ObjExpr, ReflMDExpr,
                                                   Range.getBegin());
        if (!FnExpr)
          return true;
      }

      MutableArrayRef<Expr *> ArgView(
            ArgExprs.begin() + (handle_member_func ? 1 : 0), ArgExprs.end());
      CallExpr = Meta.SynthesizeCallExpr(FnExpr, ArgView);
    }
  }

  if (!CallExpr)
    return Diagnoser(Range.getBegin(), diag::metafn_invalid_call_expr) << Range;

  if (CallExpr->isTypeDependent() || CallExpr->isValueDependent())
    return true;

  if (!CallExpr->getType()->isStructuralType() && !CallExpr->isLValue())
    return Diagnoser(Range.getBegin(), diag::metafn_returns_non_structural_type)
        << CallExpr->getType() << Range;

  Expr::EvalResult EvalResult;
  if (!CallExpr->EvaluateAsConstantExpr(EvalResult, C))
    return Diagnoser(Range.getBegin(),
                     diag::metafn_invocation_not_constant_expr)
        << Range;

  // If this is an lvalue to a function, promote the result to reflect
  // the declaration.
  if (CallExpr->getType()->isFunctionType() &&
      EvalResult.Val.getKind() == APValue::LValue &&
      EvalResult.Val.getLValueOffset().isZero())
    if (!EvalResult.Val.hasLValuePath() ||
         EvalResult.Val.getLValuePath().size() == 0)
      if (APValue::LValueBase LVBase = EvalResult.Val.getLValueBase();
          LVBase.is<const ValueDecl *>())
        return SetAndSucceed(
              Result,
              makeReflection(
                  const_cast<ValueDecl *>(LVBase.get<const ValueDecl *>())));

  return SetAndSucceed(Result, EvalResult.Val.Lift(CallExpr->getType()));
}

bool is_string_literal(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  assert(Args[0]->getType()->isPointerType());
  assert(ResultTy == C.BoolTy);

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue::LValueBase Base = RV.getLValueBase();
  const Expr *BaseE = Base.dyn_cast<const Expr *>();
  return SetAndSucceed(
      Result, makeBool(C, isa_and_nonnull<StringLiteral>(BaseE)));
}

bool string_literal_from(APValue &Result, ASTContext &C, MetaActions &Meta,
                         EvalFn Evaluator, DiagFn Diagnoser,
                         bool AllowInjection, QualType ResultTy,
                         SourceRange Range, ArrayRef<Expr *> Args,
                         Decl *ContainingDecl) {
  assert(Args[0]->getType()->isPointerType());
  assert(ResultTy->isPointerType());

  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;

  APValue::LValueBase Base = RV.getLValueBase();
  const Expr *BaseE = Base.dyn_cast<const Expr *>();

  if (isa_and_nonnull<StringLiteral>(BaseE))
    return SetAndSucceed(
        Result, APValue(Base, CharUnits::Zero(), APValue::NoLValuePath(),
                        /*IsNullPtr=*/false));
  return SetAndSucceed(Result,
                       APValue((const ValueDecl *)nullptr, CharUnits::Zero(),
                               APValue::NoLValuePath(), /*IsNullPtr=*/true));
}

bool is_overload_set(APValue &Result, ASTContext &C, MetaActions &Meta,
                     EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                     QualType ResultTy, SourceRange Range,
                     ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue RV;
  if (!Evaluator(RV, Args[0], true))
    return true;
  return SetAndSucceed(Result, makeBool(C, RV.isReflectedOverloadSet()));
}

// make_overload_set(data, n): the overload set of the n functions, function
// templates, and overload sets (whose candidates are included) at data. One
// candidate is reflected as itself.
bool make_overload_set(APValue &Result, ASTContext &C, MetaActions &Meta,
                       EvalFn Evaluator, DiagFn Diagnoser, bool AllowInjection,
                       QualType ResultTy, SourceRange Range,
                       ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue NumV;
  if (!Evaluator(NumV, Args[1], true))
    return true;
  uint64_t N = NumV.getInt().getZExtValue();

  SmallVector<NamedDecl *, 8> Candidates;
  for (uint64_t K = 0; K != N; ++K) {
    llvm::APInt Idx(C.getTypeSize(C.getSizeType()), K, false);
    Expr *Element =
        IntegerLiteral::Create(C, Idx, C.getSizeType(), Args[0]->getExprLoc());
    Element =
        new (C) ArraySubscriptExpr(Args[0], Element, C.MetaInfoTy, VK_LValue,
                                   OK_Ordinary, Range.getBegin());
    APValue E;
    if (!Evaluator(E, Element, true))
      return true;
    E = MaybeUnproxy(C, E);

    if (E.isReflectedOverloadSet()) {
      llvm::append_range(Candidates, E.getReflectedOverloadSet()->decls());
      continue;
    }
    NamedDecl *ND = nullptr;
    if (E.isReflectedDecl())
      ND = dyn_cast<FunctionDecl>(E.getReflectedDecl());
    else if (E.isReflectedTemplate())
      ND = dyn_cast_or_null<FunctionTemplateDecl>(
          E.getReflectedTemplate().getAsTemplateDecl());
    // Constructors and destructors are not found by name lookup, so they are
    // never candidates.
    if (!ND || isa<CXXConstructorDecl, CXXDestructorDecl>(ND->getAsFunction()))
      return DiagnoseReflectionKind(Diagnoser, Range,
                                    "a function, function template, or "
                                    "overload set",
                                    DescriptionOf(E));
    Candidates.push_back(ND);
  }
  if (Candidates.empty())
    return Diagnoser(Range.getBegin(), diag::metafn_overload_set_empty)
           << Range;

  // Member call syntax (obj.[: r :]) needs a class for the object: if any
  // candidate is a non-static member function, all must be members of one
  // class or of its bases (as lookup of a member name can find).
  auto ClassOf = [](NamedDecl *D) {
    return dyn_cast<CXXRecordDecl>(D->getDeclContext()->getRedeclContext());
  };
  auto *NonStatic = llvm::find_if(Candidates, [](NamedDecl *D) {
    auto *MD = dyn_cast<CXXMethodDecl>(D->getAsFunction());
    return MD && MD->isInstance();
  });
  if (NonStatic != Candidates.end()) {
    auto IsOrDerivesFrom = [](CXXRecordDecl *X, CXXRecordDecl *Y) {
      return X->getCanonicalDecl() == Y->getCanonicalDecl() ||
             (X->hasDefinition() && X->isDerivedFrom(Y));
    };
    // The most derived class among the candidates', if there is one.
    CXXRecordDecl *Object = nullptr;
    for (NamedDecl *D : Candidates) {
      CXXRecordDecl *RD = ClassOf(D);
      if (!RD)
        return Diagnoser(Range.getBegin(),
                         diag::metafn_overload_set_mixed_members)
               << *NonStatic << D << Range;
      if (!Object || IsOrDerivesFrom(RD, Object))
        Object = RD;
    }
    for (NamedDecl *D : Candidates)
      if (!IsOrDerivesFrom(Object, ClassOf(D)))
        return Diagnoser(Range.getBegin(),
                         diag::metafn_overload_set_mixed_members)
               << *NonStatic << D << Range;
  }

  return SetAndSucceed(Result, makeOverloadSetReflection(C, Candidates));
}

// lookup(scope, name, length, op, ctx-scope, ctx-designating-class): what
// qualified lookup of the name -- an identifier, or (for a nonzero 'op') an
// operator function name -- in a namespace, class, or enumeration finds, as
// ^^scope::name would reflect it: an entity, or an overload set. The null
// reflection if nothing is found, the lookup is ambiguous, or nothing found
// is accessible in the context. (Of an overloaded name, the accessible
// candidates.)
bool lookup(APValue &Result, ASTContext &C, MetaActions &Meta, EvalFn Evaluator,
            DiagFn Diagnoser, bool AllowInjection, QualType ResultTy,
            SourceRange Range, ArrayRef<Expr *> Args, Decl *ContainingDecl) {
  APValue ScopeV, CtxScope, CtxDesignating;
  if (!Evaluator(ScopeV, Args[0], true) ||
      !Evaluator(CtxScope, Args[4], true) ||
      !Evaluator(CtxDesignating, Args[5], true))
    return true;
  auto NotFound = [&] {
    return SetAndSucceed(Result, makeReflection(nullptr));
  };

  // The scope.
  ScopeV = MaybeUnproxy(C, ScopeV);
  DeclContext *DC = nullptr;
  if (ScopeV.isReflectedNamespace()) {
    Decl *D = ScopeV.getReflectedNamespace();
    if (auto *NAD = dyn_cast<NamespaceAliasDecl>(D))
      D = NAD->getNamespace();
    DC = cast<DeclContext>(D);
  } else if (ScopeV.isReflectedType()) {
    QualType QT = ScopeV.getReflectedType();
    if (isTypeAlias(QT))
      QT = desugarType(QT, /*UnwrapAliases=*/true, /*DropCV=*/false,
                       /*DropRefs=*/false);
    ensureDeclared(C, QT, Range.getBegin());
    Decl *TD = findTypeDecl(QT);
    if (auto *RD = dyn_cast_or_null<CXXRecordDecl>(TD)) {
      // As for members_of: a class being defined has what it has declared so
      // far; any other class is completed (instantiated) first.
      if (!RD->isBeingDefined() && !Meta.EnsureInstantiated(RD, Range))
        return true;
      if (CXXRecordDecl *Def = RD->getDefinition())
        DC = Def;
      else if (RD->isBeingDefined())
        DC = RD;
    } else if (auto *ED = dyn_cast_or_null<EnumDecl>(TD)) {
      DC = ED->getDefinition();
    }
  }
  if (!DC)
    return DiagnoseReflectionKind(
        Diagnoser, Range,
        "a namespace, complete class type, or enumeration type",
        DescriptionOf(ScopeV));

  // The name.
  DeclarationName Name;
  if (readDeclarationName(C, Evaluator, Diagnoser, Range, Args[1], Args[2],
                          Args[3], Name))
    return true;

  // P4340 ext: 'operator template' can be named only in its own declaration,
  // so ^^S::operator template is ill-formed -- and lookup finds nothing.
  if (Name.getCXXOverloadedOperator() == OO_Template)
    return NotFound();

  SmallVector<NamedDecl *, 4> Found;
  if (!Meta.LookupQualified(DC, Name, Range.getBegin(), Found))
    return NotFound();

  // Access, in a class: keep what the context may name.
  if (auto *RD = dyn_cast<CXXRecordDecl>(DC);
      RD && !CtxScope.isNullReflection()) {
    DeclContext *AccessDC = nullptr;
    if (CtxScope.isReflectedType())
      AccessDC = dyn_cast_or_null<DeclContext>(
          findTypeDecl(CtxScope.getReflectedType()));
    else if (CtxScope.isReflectedNamespace())
      AccessDC = dyn_cast<DeclContext>(CtxScope.getReflectedNamespace());
    else if (CtxScope.isReflectedDecl())
      AccessDC = dyn_cast<DeclContext>(CtxScope.getReflectedDecl());
    CXXRecordDecl *NamingCls = RD;
    CtxDesignating = MaybeUnproxy(C, CtxDesignating);
    if (CtxDesignating.isReflectedType())
      if (auto *D = dyn_cast_or_null<CXXRecordDecl>(
              findTypeDecl(CtxDesignating.getReflectedType())))
        NamingCls = D->getDefinition() ? D->getDefinition() : D;
    if (AccessDC)
      llvm::erase_if(Found, [&](NamedDecl *D) {
        return !Meta.IsAccessible(D, AccessDC, NamingCls);
      });
    if (Found.empty())
      return NotFound();
  }

  // Functions and function templates: their overload set (or the one).
  if (llvm::all_of(Found, [](NamedDecl *D) {
        return isa<FunctionDecl, FunctionTemplateDecl>(D->getUnderlyingDecl());
      }))
    return SetAndSucceed(Result, makeOverloadSetReflection(C, Found));
  if (Found.size() != 1)
    return NotFound();

  // Anything else, as ^^ reflects it.
  NamedDecl *D = Found.front();
  if (isa<UsingShadowDecl>(D)) {
    if (C.getLangOpts().EntityProxyReflection)
      return SetAndSucceed(Result, makeReflection(D));
    D = D->getUnderlyingDecl();
  }
  if (auto *TyDecl = dyn_cast<TypeDecl>(D))
    return SetAndSucceed(Result, makeReflection(C.getTypeDeclType(TyDecl)));
  return SetAndSucceed(Result, makeReflection(D->getCanonicalDecl()));
}

}  // end namespace clang
