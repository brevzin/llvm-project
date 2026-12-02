// Copyright 2026 Jump Trading LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// -fdump-macro-expansions prints each macro expansion, inject_members
// callback, and queue_injection to stderr.
//
// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions 2>&1 | FileCheck %s
// RUN: %clang %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions 2>&1 | FileCheck %s

#include "Inputs/token-sequence.h"
using std::meta::token_sequence;
using info = decltype(^^int);

namespace std::meta {
consteval auto queue_injection(token_sequence) -> void;
consteval auto queue_injection(info, token_sequence) -> void;
} // namespace std::meta

namespace N {
__macro make_struct(token_sequence name) {
  return ^^{ struct \(name) { int x; }; };
}
} // namespace N

// CHECK: macro 'N::make_struct':
// CHECK-NEXT:   struct S {
// CHECK-NEXT:     int x;
// CHECK-NEXT:   };
N::make_struct!(S);
S s{1};

__macro add(int a, int b) {
  return ^^{ (\(a) + \(b)) };
}

// CHECK: macro 'add':
// CHECK-NEXT:   (1 + 2)
constexpr int sum = add!(1, 2);
static_assert(sum == 3);

// CHECK: queue_injection:
// CHECK-NEXT:   constexpr int injected_val = 7;
consteval {
  std::meta::queue_injection(^^{ constexpr int injected_val = 7; });
}
static_assert(injected_val == 7);

namespace target {
}
// CHECK: queue_injection into 'target':
// CHECK-NEXT:   constexpr int in_target = 9;
consteval {
  std::meta::queue_injection(^^target, ^^{ constexpr int in_target = 9; });
}
static_assert(target::in_target == 9);

struct AddMember {
  consteval auto inject_members(info) const -> token_sequence {
    return ^^{ int y = 42; };
  }
};

// CHECK: inject_members into 'WithMember':
// CHECK-NEXT:   int y = 42;
struct [[=AddMember{}]] WithMember {};
static_assert(WithMember{}.y == 42);
