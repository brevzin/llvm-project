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
// [dcl.type.decltype]: if E is an unparenthesized splice-expression,
// decltype(E) is the type of the entity, object, or value designated by the
// splice-specifier of E. Parenthesized, the usual value-category rules apply.

#include <meta>
#include <tuple>
#include <type_traits>

#define CHECK(E, ...) static_assert(std::is_same_v<decltype(E), __VA_ARGS__>)

int v;
int& rv           = v;
int&& rrv         = 1;
const int cv      = 1;
using IntRef      = int&;
IntRef sugared_rv = v;
int fn(int);
enum E { e0 };
struct M {
  int m;
  int& r;
  static int s;
  static const int cs = 1;
};
struct T {
  int x;
};
constexpr T tobj{1};

// Variables, functions, enumerators, static data members.
CHECK([:^^v:], int);
CHECK([:^^rv:], int&);
CHECK([:^^rrv:], int&&);
CHECK([:^^cv:], const int);
CHECK([:^^sugared_rv:], int&);
CHECK([:^^fn:], int(int));
CHECK([:^^e0:], E);
CHECK([:^^M::s:], int);
CHECK([:^^M::cs:], const int);

// Objects and values.
CHECK([:std::meta::reflect_constant(1):], int);
CHECK([:std::meta::object_of(^^tobj):], const T);

// Parenthesized splices are ordinary expressions.
CHECK(([:^^v:]), int&);
CHECK(([:^^rrv:]), int&);
CHECK(([:^^cv:]), const int&);
CHECK(([:std::meta::reflect_constant(1):]), int);
CHECK(([:std::meta::object_of(^^tobj):]), const T&);

// Class member access through a splice is a class member access.
void members(M m) {
  CHECK(m.[:^^M::m:], int);
  CHECK(m.[:^^M::r:], int&);
  CHECK((m.[:^^M::m:]), int&);
}

// Structured bindings: the type is the referenced type ([dcl.struct.bind]).
struct Agg {
  int& r;
  const int c;
  int i;
};
std::tuple<int&> tref{v};
auto [tx]         = tref;
auto [ay, az, ai] = Agg{v, 1, 2};
auto [tw]         = std::tuple(1);
const auto [ci]   = std::tuple(1);

CHECK([:^^tx:], int&);
CHECK([:^^ay:], int&);
CHECK([:^^az:], const int);
CHECK([:^^ai:], int);
CHECK([:^^tw:], int);
CHECK([:^^ci:], const int);
CHECK(([:^^tx:]), int&);
CHECK(([:^^az:]), const int&);
CHECK(([:^^tw:]), int&);

// The splices agree with naming the binding directly.
CHECK([:^^tx:], decltype(tx));
CHECK([:^^ay:], decltype(ay));
CHECK([:^^az:], decltype(az));
CHECK([:^^tw:], decltype(tw));

// Dependent splices are resolved on instantiation.
template <std::meta::info R>
using splice_decltype = decltype([:R:]);
static_assert(std::is_same_v<splice_decltype<^^v>, int>);
static_assert(std::is_same_v<splice_decltype<^^rv>, int&>);
static_assert(std::is_same_v<splice_decltype<^^tx>, int&>);

int main() {
  // Splicing a reference binding is usable at runtime, too.
  [:^^tx:] = 42;
  return v == 42 ? 0 : 1;
}
