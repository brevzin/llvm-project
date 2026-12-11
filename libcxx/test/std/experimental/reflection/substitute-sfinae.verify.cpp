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
// [meta.reflection.substitute]
// Verify that std::meta::can_substitute is SFINAE-friendly in the immediate
// context for alias, function, and variable templates, while still diagnosing
// hard errors outside the immediate context.

#include <concepts>
#include <iterator>
#include <meta>
#include <utility>

using std::meta::can_substitute;
using std::meta::substitute;

namespace alias_sfinae {
template <class T>
using member_type = typename T::type;

struct HasType {
  using type = int;
};

static_assert(can_substitute(^^member_type, {^^HasType}));
static_assert(!can_substitute(^^member_type, {^^int}));
static_assert(!can_substitute(^^member_type, {^^int}));

// Expression SFINAE via decltype.
template <class T>
using begin_result = decltype(std::declval<T&>().begin());

struct HasBegin {
  int* begin();
};

static_assert(can_substitute(^^begin_result, {^^HasBegin}));
static_assert(!can_substitute(^^begin_result, {^^int}));

// Standard alias template.
static_assert(can_substitute(^^std::iter_value_t, {^^int*}));
static_assert(!can_substitute(^^std::iter_value_t, {^^int}));

// Constrained function call in decltype.
template <class T>
  requires std::integral<T>
int only_int(T);

template <class T>
using call_only_int = decltype(only_int(std::declval<T>()));

static_assert(can_substitute(^^call_only_int, {^^int}));
static_assert(!can_substitute(^^call_only_int, {^^double}));

// Access-checking SFINAE.
class Secret {
  using type = int;
};
static_assert(!can_substitute(^^member_type, {^^Secret}));
}  // namespace alias_sfinae

namespace function_sfinae {
struct HasType {
  using type = int;
};

template <class T>
auto fn_ret(T) -> typename T::type;

static_assert(can_substitute(^^fn_ret, {^^HasType}));
static_assert(!can_substitute(^^fn_ret, {^^int}));
static_assert(!can_substitute(^^fn_ret, {^^int}));

template <class T>
void fn_param(typename T::type);

static_assert(can_substitute(^^fn_param, {^^HasType}));
static_assert(!can_substitute(^^fn_param, {^^int}));
static_assert(!can_substitute(^^fn_param, {^^int}));

template <class T>
  requires std::integral<T>
void constrained_fn(T);

static_assert(can_substitute(^^constrained_fn, {^^int}));
static_assert(!can_substitute(^^constrained_fn, {^^double}));
}  // namespace function_sfinae

namespace variable_sfinae {
struct HasType {
  using type = int;
};

template <class T>
typename T::type var_t{};

static_assert(can_substitute(^^var_t, {^^HasType}));
static_assert(!can_substitute(^^var_t, {^^int}));
static_assert(!can_substitute(^^var_t, {^^int}));

template <class T>
  requires std::integral<T>
constexpr int constrained_var = 0;

static_assert(can_substitute(^^constrained_var, {^^int}));
static_assert(!can_substitute(^^constrained_var, {^^double}));
}  // namespace variable_sfinae

namespace non_immediate_hard_error {
template <class T>
struct HardErr {
  static_assert(sizeof(T) == 0);  // expected-error {{static assertion failed}}
  using type = int;
};

template <class T>
using hard_alias = typename HardErr<T>::type;  // expected-note {{in instantiation of template class}}

constexpr bool b = can_substitute(^^hard_alias, {^^int});  // expected-note {{in instantiation of template type alias}}
}  // namespace non_immediate_hard_error

int main() {}
