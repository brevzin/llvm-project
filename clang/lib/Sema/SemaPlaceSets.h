//===- SemaPlaceSets.h - Experimental checked borrows ----------*- C++ -*-===//
// Copyright Jump Trading LLC
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_LIB_SEMA_SEMAPLACESETS_H
#define LLVM_CLANG_LIB_SEMA_SEMAPLACESETS_H

namespace clang {
class CXXRecordDecl;
class Sema;

void checkPlaceSetInvariant(Sema &S, const CXXRecordDecl *Record);
} // namespace clang

#endif
