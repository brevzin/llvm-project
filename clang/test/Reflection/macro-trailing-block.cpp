//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// RUN: %clang_cc1 %s -std=c++2d -freflection -fconsteval-operations -fsyntax-only -verify

#include "Inputs/token-sequence.h"

using std::meta::token_sequence;

// ---------------------------------------------------------------------------
// 1. Declaration macros: namespace scope, class scope, greedy raw param
// ---------------------------------------------------------------------------

namespace decl_macros {

// A macro whose last parameter is token_sequence accepts either
// 'define_fn!(name, { ... });' or 'define_fn!(name) { ... }' (no ';').
__macro define_fn(token_sequence name, token_sequence body) {
  return ^^{ constexpr auto \(name)() -> int \(body) };
}

define_fn!(from_trailing) {
  return 42;
}

define_fn!(from_parens, {
  return 7;
});

static_assert(from_trailing() == 42);
static_assert(from_parens() == 7);

// Greedy raw parameter before the trailing block: commas inside '<...>' do not
// split the first argument when the trailing '{ ... }' supplies the second.
__macro define_pair_template(token_sequence head, token_sequence body) {
  return ^^{
    template <\(head)>
    struct Pair \(body);
  };
}

define_pair_template!(class K, class V) {
  K first;
  V second;
}

static_assert(Pair<int, long>{1, 2}.second == 2);

// Class-scope declaration macro with trailing block (no ';').
__macro member_fn(token_sequence name, token_sequence body) {
  return ^^{ constexpr int \(name)() const \(body) };
}

struct S {
  int x;
  member_fn!(get) {
    return x + 1;
  }
};
static_assert(S{41}.get() == 42);

}  // namespace decl_macros

// ---------------------------------------------------------------------------
// 2. Statement macros: compound, substatement, brackets, raw + expr params
// ---------------------------------------------------------------------------

namespace stmt_macros {

__macro repeat(int n, token_sequence body) {
  return ^^{
    for (int __i = 0; __i < \(n); ++__i) \(body)
  };
}

__macro with_raw(token_sequence init, token_sequence body) {
  return ^^{
    {
      \(init);
      \(body)
    }
  };
}

constexpr int test_stmt() {
  int total = 0;
  repeat!(4) {
    total += 10;
  }
  repeat![2] {
    total += 1;
  }
  with_raw!(int a = 3, b = 4) {
    total += a + b;
  }
  // Substatement of if/else without semicolon.
  if (total > 0)
    repeat!(1) {
      total += 5;
    }
  else
    total = -1;
  return total;
}
static_assert(test_stmt() == 40 + 2 + 7 + 5);

}  // namespace stmt_macros

// ---------------------------------------------------------------------------
// 3. Expression macros & member macros
// ---------------------------------------------------------------------------

namespace expr_macros {

__macro run_block(int init, token_sequence body) {
  return ^^{
    [&](int x) -> int \(body) (\(init))
  };
}

struct Runner {
  int base;
  __macro run(this Runner const& self, int delta, token_sequence body) {
    return ^^{
      [&](int x) -> int \(body) (\(self).base + \(delta))
    };
  }
};

// Explicit template arguments + trailing block.
template <class R>
__macro run_typed(int init, token_sequence body) {
  return ^^{
    [&](int x) -> \(^^R) \(body) (\(init))
  };
}

constexpr int test_expr() {
  int a = run_block!(10) {
    return x * 2;
  };
  Runner r{15};
  int b = r.run!(5) {
    return x + 1;
  };
  int c = run_typed!<int>(7) {
    return x + 3;
  };
  return a + b + c;
}
static_assert(test_expr() == 20 + 21 + 10);

// Raw pack + trailing block appends the block to the pack.
__macro count_all(token_sequence... parts) {
  return ^^{ \(sizeof...(parts)) };
}
static_assert(count_all!(a, b) { c } == 3);

}  // namespace expr_macros

// ---------------------------------------------------------------------------
// 4. Deferred / dependent macros (unknown shape at parse time)
// ---------------------------------------------------------------------------

namespace deferred_macros {

struct Provider {
  static __macro make_val(token_sequence name, token_sequence body) {
    return ^^{ static constexpr auto \(name)() -> int \(body) };
  }
  static __macro make_pair(token_sequence head, token_sequence body) {
    return ^^{ template <\(head)> struct Pair \(body); };
  }
  static __macro repeat(int n, token_sequence body) {
    return ^^{ for (int __i = 0; __i < \(n); ++__i) \(body) };
  }
  static __macro eval(int x, token_sequence body) {
    return ^^{ [&](int v) -> int \(body) (\(x)) };
  }
  int k;
  __macro member_eval(this Provider const& self, int x, token_sequence body) {
    return ^^{ [&](int v) -> int \(body) (\(self).k + \(x)) };
  }
};

template <class P>
struct Box {
  P::make_val!(val) {
    return 99;
  }
  P::make_pair!(class K, class V) {
    K first;
    V second;
  }
};
static_assert(Box<Provider>::val() == 99);
static_assert(Box<Provider>::Pair<int, long>{1, 2}.second == 2);

template <class P>
constexpr int call_dependent(P p) {
  int a = P::eval!(6) {
    return v * 7;
  };
  int b = p.member_eval!(3) {
    return v + 1;
  };
  int c = 0;
  P::repeat!(3) {
    c += 5;
  }
  return a + b + c;
}
static_assert(call_dependent(Provider{10}) == 42 + 14 + 15);

// Nested templates where the dependent macro stays dependent across the outer
// instantiation.
template <class P>
struct Outer {
  template <class U>
  static constexpr int go(P p, U u) {
    return p.member_eval!(u) {
      return v * 2;
    };
  }
};
static_assert(Outer<Provider>::go(Provider{10}, 5) == 30);

}  // namespace deferred_macros

// ---------------------------------------------------------------------------
// 5. Non-ambiguity with requires-clauses and non-raw macros
// ---------------------------------------------------------------------------

namespace no_steal {

__macro truthy(auto&& x) {
  return ^^{ bool(\(x)) };
}

// Trailing requires-clause directly before function/lambda body: truthy! has
// no trailing token_sequence parameter, so it must not consume '{ ... }'.
template <class T>
constexpr int f() requires truthy!(true) {
  return 123;
}
static_assert(f<int>() == 123);

constexpr auto lam = []<class T>() requires truthy!(true) {
  return 456;
};
static_assert(lam.template operator()<int>() == 456);

// A non-raw macro in statement position followed by '{' still diagnoses a
// missing ';' rather than swallowing the compound statement.
void bad_stmt() {
  truthy!(1)  // expected-error {{expected ';' after expression}}
  {
    int y = 0;
    (void)y;
  }
}

// Unmatched bracket inside trailing block is diagnosed cleanly.
void bad_block() {
  stmt_macros::repeat!(1) { [) }  // expected-error {{expected ']'}}
}

}  // namespace no_steal
