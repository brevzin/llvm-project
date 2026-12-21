//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// RUN: %clang_cc1 -std=c++2c -freflection -triple x86_64-unknown-linux-gnu -emit-llvm -o - %s | FileCheck %s
// RUN: %clang_cc1 -std=c++2c -freflection -triple x86_64-unknown-linux-gnu -O2 -disable-llvm-passes -emit-llvm -o /dev/null %s

// A 'break' out of an expansion statement (or a 'continue' in its last
// expansion) runs the cleanups of the statement's own scope, exactly once,
// before reaching the end of the statement. This used to crash if nothing else
// reached the end. (With optimizations, the lifetime markers of the variables
// the statement declares are enough of a cleanup.)

struct Aggregate { int x, y; };
struct Dtor { ~Dtor(); };
bool cond(int);
void after();

// CHECK-LABEL: define {{.*}} @_Z12always_breakRK9Aggregate(
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: call void @_ZN4DtorD1Ev
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: call void @_Z5afterv()
// CHECK: ret void
void always_break(Aggregate const& a) {
  template for (Dtor d; auto e : a) { break; }
  after();
}

// CHECK-LABEL: define {{.*}} @_Z15always_continueRK9Aggregate(
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: call void @_ZN4DtorD1Ev
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: call void @_Z5afterv()
// CHECK: ret void
void always_continue(Aggregate const& a) {
  template for (Dtor d; auto e : a) { continue; }
  after();
}

// All of the exits share the one cleanup, which leads to 'expand.end' without
// passing through it first.
// CHECK-LABEL: define {{.*}} @_Z11maybe_breakRK9Aggregate(
// CHECK: call void @_ZN4DtorD1Ev
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: expand.end:
// CHECK-NOT: call void @_ZN4DtorD1Ev
// CHECK: call void @_Z5afterv()
// CHECK: ret void
void maybe_break(Aggregate const& a) {
  template for (Dtor d; auto e : a) { if (cond(e)) break; }
  after();
}

// No init-statement: crashed only with lifetime markers.
void no_init(Aggregate const& a) {
  template for (auto e : a) { break; }
}
