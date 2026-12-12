// Copyright 2026 Jump Trading LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
// -fdump-macro-expansions folds macros emitted by an expansion or injection
// into the enclosing dump. =all shows the individual evaluation steps.
//
// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions 2>&1 | FileCheck %s
// RUN: %clang %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions 2>&1 | FileCheck %s
// RUN: %clang_cc1 %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions=final 2>&1 | FileCheck %s
// RUN: %clang %s -std=c++26 -freflection -fsyntax-only \
// RUN:   -fdump-macro-expansions=all 2>&1 | FileCheck %s --check-prefix=ALL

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

namespace N {
__macro one() { return ^^{ 1 }; }
__macro step(token_sequence body) {
  return ^^{ int x = N::one!(); $body };
}
} // namespace N

// The last expansion alone would lose both the setup and the return.
__macro loop(token_sequence body) {
  return ^^{ int y = 0; N::step!($body); return y; };
}

// CHECK: macro 'loop':
// CHECK-NEXT:   int y = 0;
// CHECK-NEXT:   int x = 1;
// CHECK-NEXT:   {
// CHECK-NEXT:     y += x;
// CHECK-NEXT:   };
// CHECK-NEXT:   return y;
// CHECK-NOT: macro 'N::
// ALL: macro 'loop':
// ALL-NEXT:   int y = 0;
// ALL-NEXT:   N::step!(
// ALL: macro 'N::step':
// ALL-NEXT:   int x = N::one!();
// ALL: macro 'N::one':
// ALL-NEXT:   1
constexpr int run() {
  loop!() { y += x; }
}
static_assert(run() == 1);

// Siblings can have identical source locations.
__macro twice(token_sequence expr) { return ^^{ $expr + $expr }; }
__macro declare() { return ^^{ constexpr int two = twice!(N::one!()); }; }
// CHECK: macro 'declare':
// CHECK-NEXT:   constexpr int two = 1 + 1;
// CHECK-NOT: macro {{.*}}
declare!();
static_assert(two == 2);

// CHECK: queue_injection:
// CHECK-NEXT:   constexpr int three = 1 + 2;
// CHECK-NOT: macro 'N::one'
consteval {
  std::meta::queue_injection(^^{ constexpr int three = N::one!() + 2; });
}
static_assert(three == 3);

// A deferred invocation starts its own dump at instantiation.
__macro inc(int i) { return ^^{ ($i + N::one!()) }; }
template <class T> constexpr int plus_one(T i) { return inc!(i); }
// CHECK: macro 'inc':
// CHECK-NEXT:   (i + 1)
// CHECK-NOT: macro 'N::one'
static_assert(plus_one(2) == 3);

// Replace the receiver/operands too, not just the macro name or operator.
struct Value {
  int n;
  __macro get(this Value const& self) { return ^^{ ($self).n }; }
  __macro operator-(this Value const& self) { return ^^{ (-$self.n) }; }
};
__macro combine() { return ^^{ p->get!() + -Value{1} }; }
// CHECK: macro 'combine':
// CHECK-NEXT: {{^ *}}(*p).n + (-Value{1}.n)
// CHECK-NOT: macro {{.*}}
constexpr int combine_values(Value const *p) { return combine!(); }
constexpr Value v{2};
static_assert(combine_values(&v) == 1);
