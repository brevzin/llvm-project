//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// UNSUPPORTED: c++03 || c++11 || c++14 || c++17 || c++20
// ADDITIONAL_COMPILE_FLAGS: -freflection

// <experimental/reflection>
//
// Tests std::meta::parse_declaration, parse_template_head,
// parameter_list_for, parameter_types_for, return_type_for, respell,
// parameters_mention, and their unification with declaration_of.

#include <cassert>
#include <debugging>
#include <meta>
#include <utility>
#include <vector>

namespace foo {
using iterator = double;
}

struct Existing {
  int bar(int (*fp)(char), double d = 2.5) const;
};

consteval void check(bool b, char const* msg) {
  if (!b)
    std::consteval_error_str("parse-declaration-test", msg);
}

__macro run_checks(std::meta::token_sequence) {
  // 1. Complex declarators: function pointers (named & unnamed), default args,
  //    array references, trailing return type, cv-qualifiers, and `rest`.
  auto [d1, rest1] = std::meta::parse_declaration(
      ^^{ auto f(int (*p)(char), int q = -1, int (*)(char), int (&a)[3]) const -> void; auto next() -> int; });
  check(std::meta::is_declaration_spec(d1), "is_declaration_spec(d1)");
  check(std::meta::identifier_of(d1) == "f", "identifier_of(d1)");
  check(std::meta::is_const(d1), "is_const(d1)");
  check(!std::meta::is_volatile(d1), "!is_volatile(d1)");
  check(!std::meta::is_lvalue_reference_qualified(d1), "!lvalue ref");
  check(!std::meta::is_rvalue_reference_qualified(d1), "!rvalue ref");
  check(rest1 == ^^{ ; auto next() -> int; }, "rest1");

  check(std::meta::parameter_list_for(d1, {.defaults = false}) ==
            ^^{ int (*p)(char), int q, int (*p2)(char), int (&a)[3] },
        "pl_nodef");
  check(std::meta::parameter_list_for(d1, {.defaults = true}) ==
            ^^{ int (*p)(char), int q = -1, int (*p2)(char), int (&a)[3] },
        "pl_def");
  check(std::meta::parameter_types_for(d1) ==
            ^^{ int (*)(char), int, int (*)(char), int (&)[3] },
        "ptypes");
  check(std::meta::argument_list_for(d1) ==
            ^^{ static_cast<decltype(p)&&>(p), static_cast<decltype(q)&&>(q),
                static_cast<decltype(p2)&&>(p2), static_cast<decltype(a)&&>(a) },
        "args");
  check(std::meta::return_type_for(d1) == ^^{ void }, "ret");

  // 2. Scope-aware respell (including inside defaults) + parameters_mention.
  auto [d2, rest2] = std::meta::parse_declaration(
      ^^{ auto g(iterator (*p)(foo::iterator), iterator it = iterator{}) && -> iterator { return it; } },
      {.enclosing_template = ^^{ class iterator }});
  check(std::meta::is_rvalue_reference_qualified(d2), "rvalue ref");
  check(std::meta::parameters_mention(d2, "iterator"), "mentions iterator");
  check(!std::meta::parameters_mention(d2, "other"), "!mentions other");
  check(rest2 == ^^{ { return it; } }, "rest2");

  auto d2_r = std::meta::respell(d2, "iterator", ^^{ iterator<R> });
  check(std::meta::parameter_list_for(d2_r, {.defaults = false}) ==
            ^^{ iterator<R> (*p)(foo::iterator), iterator<R> it },
        "d2_r params no defaults");
  check(std::meta::parameter_list_for(d2_r, {.defaults = true}) ==
            ^^{ iterator<R> (*p)(foo::iterator), iterator<R> it = iterator<R>{} },
        "d2_r params with defaults");
  check(std::meta::parameter_types_for(d2_r) ==
            ^^{ iterator<R> (*)(foo::iterator), iterator<R> },
        "d2_r ptypes");
  check(std::meta::return_type_for(d2_r) == ^^{ iterator<R> }, "d2_r ret");

  // Range overload of respell.
  std::vector<std::pair<std::string_view, std::meta::token_sequence>> reps = {
      {"iterator", ^^{ iter_t<R> }},
  };
  auto d2_r2 = std::meta::respell(d2, reps);
  check(std::meta::return_type_for(d2_r2) == ^^{ iter_t<R> }, "d2_r2 ret");

  // 3. operator(), traditional return type, and parameter packs.
  auto [d3, rest3] = std::meta::parse_declaration(
      ^^{ bool operator()(Arg, Args&&... rest) const; },
      {.enclosing_template = ^^{ class Arg, class... Args }});
  check(std::meta::is_operator_function(d3), "is_operator_function(d3)");
  check(std::meta::operator_of(d3) == std::meta::operators::op_parentheses,
        "operator_of(d3)");
  check(std::meta::is_const(d3), "is_const(d3)");
  check(rest3 == ^^{ ; }, "rest3");
  check(std::meta::parameter_list_for(d3) == ^^{ Arg p0, Args &&...rest },
        "d3 params");
  check(std::meta::parameter_types_for(d3) == ^^{ Arg, Args &&... },
        "d3 ptypes");
  check(std::meta::argument_list_for(d3) ==
            ^^{ static_cast<decltype(p0)&&>(p0), static_cast<decltype(rest)&&>(rest)... },
        "d3 args");
  check(std::meta::return_type_for(d3) == ^^{ bool }, "d3 ret");

  // 4. NTTP in enclosing_template + trailing requires-expression with braces before body.
  auto [d4, rest4] = std::meta::parse_declaration(
      ^^{ auto data() const -> int (&)[N] requires requires { N > 0; } { return a; } },
      {.enclosing_template = ^^{ size_t N }});
  check(rest4 == ^^{ { return a; } }, "rest4");
  check(std::meta::return_type_for(d4) == ^^{ int (&)[N] }, "d4 ret");

  // 5. parse_template_head unified with template_argument_list_for.
  auto h = std::meta::parse_template_head(^^{ class Arg, int N = 3, class... Rest });
  check(std::meta::is_declaration_spec(h), "is_declaration_spec(h)");
  check(std::meta::template_argument_list_for(h) == ^^{ Arg, N, Rest... },
        "head args");

  // 6. Accessors work identically on declaration_of(existing member).
  auto de = std::meta::declaration_of(^^Existing::bar);
  check(std::meta::parameter_list_for(de, {.defaults = false}) ==
            ^^{ int (*p0)(char), double p1 },
        "de pl_nodef");
  check(std::meta::parameter_list_for(de, {.defaults = true}) ==
            ^^{ int (*p0)(char), double p1 = 2.5 },
        "de pl_def");
  check(std::meta::parameter_types_for(de) == ^^{ int (*)(char), double },
        "de ptypes");
  check(std::meta::return_type_for(de) == ^^{ int }, "de ret");
  check(std::meta::is_const(de), "de is_const");

  return ^^{};
}

run_checks!(unused);

int main() {}
