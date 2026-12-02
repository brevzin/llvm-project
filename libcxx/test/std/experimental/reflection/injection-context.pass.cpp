//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// UNSUPPORTED: c++03 || c++11 || c++14 || c++17 || c++20 || c++23
// ADDITIONAL_COMPILE_FLAGS: -freflection -std=c++2d

// std::meta::injection_context() reflects the scope that a unary
// queue_injection(...) called here would inject into. Unlike current_class() /
// current_namespace(), it is dynamic: helper functions called from a consteval
// block or annotation callback see the block's or callback's injection target.

#include <cassert>
#include <meta>
#include <type_traits>

using std::meta::info;
using std::meta::injection_context;
using std::meta::queue_injection;

// Helper at namespace scope: current_class() would fail here, but
// injection_context() reflects whatever consteval block or callback called it.
consteval auto helper_ctx() -> info {
  return injection_context();
}

consteval auto inject_self_alias() -> void {
  info cls = injection_context();
  queue_injection(^^{
    using Self = \(cls);
  });
}

consteval auto check_eq(info actual, info expected) -> void {
  if (actual != expected)
    throw "unexpected injection_context";
}

// 1. Global namespace consteval block.
consteval {
  check_eq(injection_context(), ^^::);
  check_eq(helper_ctx(), ^^::);
}

// 2. Named namespace consteval block (and extern "C" linkage spec).
namespace ns {
consteval {
  check_eq(injection_context(), ^^ns);
  check_eq(helper_ctx(), ^^ns);
}

extern "C" {
consteval {
  check_eq(injection_context(), ^^ns);
  check_eq(helper_ctx(), ^^ns);
}
}  // extern "C"
}  // namespace ns

// 3. Class-scope consteval block, nested class, and class template.
namespace cls_test {
struct Widget {
  consteval {
    check_eq(injection_context(), ^^Widget);
    check_eq(helper_ctx(), ^^Widget);
    inject_self_alias();
  }

  struct Inner {
    consteval {
      check_eq(injection_context(), ^^Inner);
      check_eq(helper_ctx(), ^^Inner);
      inject_self_alias();
    }
  };
};

static_assert(std::is_same_v<Widget::Self, Widget>);
static_assert(std::is_same_v<Widget::Inner::Self, Widget::Inner>);

template <class T>
struct Box {
  consteval {
    check_eq(injection_context(), ^^Box<T>);
    check_eq(helper_ctx(), ^^Box<T>);
    inject_self_alias();
  }
};

static_assert(std::is_same_v<Box<int>::Self, Box<int>>);
static_assert(std::is_same_v<Box<double>::Self, Box<double>>);
}  // namespace cls_test

// 4. Function-scope consteval block.
namespace fn_test {
constexpr auto f() -> int {
  consteval {
    check_eq(injection_context(), ^^f);
    check_eq(helper_ctx(), ^^f);
    queue_injection(^^{ int x = 42; });
  }
  return x;
}
static_assert(f() == 42);
}  // namespace fn_test

// 5. Annotation callbacks: on_complete, on_template_defined, inject_members.
namespace annot_test {
struct CheckComplete {
  info expected;
  consteval auto on_complete(info) const -> void {
    if (injection_context() != expected || helper_ctx() != expected)
      throw "unexpected injection_context in on_complete";
  }
};

struct CheckTemplate {
  info expected;
  consteval auto on_template_defined(info) const -> void {
    if (injection_context() != expected || helper_ctx() != expected)
      throw "unexpected injection_context in on_template_defined";
  }
};

struct CheckInjectMembers {
  info expected;
  consteval auto inject_members(info ty) const -> std::meta::token_sequence {
    if (injection_context() != expected || helper_ctx() != expected)
      throw "unexpected injection_context in inject_members";
    return ^^{ using InjectedFrom = \(ty); };
  }
};

struct [[=CheckComplete{^^annot_test}]] [[=CheckInjectMembers{^^annot_test}]] S {
  // Nested class's callbacks still target the nearest enclosing namespace.
  struct [[=CheckComplete{^^annot_test}]] [[=CheckInjectMembers{^^annot_test}]] Nested {};
};
static_assert(std::is_same_v<S::InjectedFrom, S>);
static_assert(std::is_same_v<S::Nested::InjectedFrom, S::Nested>);

enum class [[=CheckComplete{^^annot_test}]] Color { Red, Green };

template <class T>
struct [[=CheckTemplate{^^annot_test}]] [[=CheckComplete{^^annot_test}]]
    [[=CheckInjectMembers{^^annot_test}]] Tm {
  T v;
};
static_assert(std::is_same_v<Tm<int>::InjectedFrom, Tm<int>>);
}  // namespace annot_test

int main(int, char**) {
  assert(fn_test::f() == 42);
  return 0;
}
