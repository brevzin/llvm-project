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
// Extension: type_of(r) for a reflection of a structured binding is the
// binding's referenced type ([dcl.struct.bind]) -- the same type decltype gives
// for its name. The type of the lvalue the binding names is always
// remove_reference(type_of(r)).

#include <array>
#include <meta>
#include <string>
#include <tuple>
#include <type_traits>

using std::meta::info;

int v = 0;

// Tuple-like.
std::tuple<int&> tref{v};
auto [tx]                = tref;
auto [tw]                = std::tuple(1);
const auto [ci]          = std::tuple(1);
auto& [lr1, lr2]         = *new std::tuple<int, std::string>;
static_assert(type_of(^^tx) == ^^int&);
static_assert(type_of(^^tw) == ^^int);
static_assert(type_of(^^ci) == ^^const int);
static_assert(type_of(^^lr1) == ^^int);
static_assert(type_of(^^lr2) == dealias(^^std::string));

// Aggregates.
struct Agg {
  int& r;
  const int c;
  int i;
  mutable int m;
};
auto [ar, ac, ai, am]       = Agg{v, 1, 2, 3};
const auto [car, cac, cai, cam] = Agg{v, 1, 2, 3};
static_assert(type_of(^^ar) == ^^int&);
static_assert(type_of(^^ac) == ^^const int);
static_assert(type_of(^^ai) == ^^int);
static_assert(type_of(^^am) == ^^int);
static_assert(type_of(^^car) == ^^int&);
static_assert(type_of(^^cac) == ^^const int);
static_assert(type_of(^^cai) == ^^const int);
static_assert(type_of(^^cam) == ^^int);

// Arrays.
int arr[2]       = {1, 2};
auto [a0, a1]    = arr;
auto& [ra0, ra1] = arr;
static_assert(type_of(^^a0) == ^^int);
static_assert(type_of(^^ra1) == ^^int);

// Always matches decltype.
static_assert(type_of(^^tx) == ^^decltype(tx));
static_assert(type_of(^^ar) == ^^decltype(ar));
static_assert(type_of(^^cac) == ^^decltype(cac));
static_assert(type_of(^^am) == ^^decltype(am));

// ^^decltype(e) represents a type, not an alias, even when the declared type
// of e is spelled with an alias template or a builtin template (libc++'s
// tuple_element uses __type_pack_element). Likewise for cv on an alias.
std::tuple_element_t<0, std::tuple<int&>> te = v;
static_assert(^^decltype(te) == ^^int&);
static_assert(^^std::tuple_element_t<0, std::tuple<int>> != ^^int);
static_assert(^^const std::tuple_element_t<0, std::tuple<int>> == ^^const int);
static_assert(^^std::tuple_element<0, std::tuple<int>>::type != ^^int);
static_assert(dealias(^^std::tuple_element<0, std::tuple<int>>::type) == ^^int);

// Bindings declared in a function template and in an expansion statement.
struct response_file {};
struct other {};

template <class Options>
constexpr bool has_response_file(const Options& options) {
  template for (const auto& [option, name] : options) {
    if constexpr (remove_cvref(type_of(^^option)) == ^^response_file)
      return true;
    static_assert(type_of(^^name) == ^^decltype(name));
  }
  return false;
}
static_assert(has_response_file(std::make_tuple(std::pair(other{}, 1), std::pair(response_file{}, 2))));
static_assert(!has_response_file(std::make_tuple(std::pair(other{}, 1))));

template <class T>
consteval info first_binding_type() {
  T t{};
  [[maybe_unused]] auto& [first, ...rest] = t;
  return type_of(^^first);
}
static_assert(first_binding_type<std::tuple<long, int>>() == ^^long);
static_assert(first_binding_type<std::array<char, 3>>() == ^^char);

int main() {}
