//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// RUN: %clang_cc1 -std=c++2d -freflection -verify %s

// P4340 ext: the identity of string literals in template arguments.

namespace std::meta {
  using info = decltype(^^::);
  namespace __define_static {
    template <class T, T... Vs>
    inline constexpr T FixedArray[sizeof...(Vs)]{Vs...};
  }
}

template <auto V> struct Tag { };
template <class T, class U> constexpr bool same = false;
template <class T> constexpr bool same<T, T> = true;

constexpr char const* foo = "foo";

// Literals with the same contents are the same argument, and literals with
// different contents are different ones.
struct Array { char const* p[1]; };
static_assert(same<Tag<Array{{foo}}>, Tag<Array{{"foo"}}>>);
static_assert(!same<Tag<Array{{foo}}>, Tag<Array{{"bar"}}>>);

struct Nested { char const* p[2][1]; };
static_assert(same<Tag<Nested{{{foo}, {"x"}}}>, Tag<Nested{{{"foo"}, {"x"}}}>>);
static_assert(!same<Tag<Nested{{{foo}, {"x"}}}>, Tag<Nested{{{foo}, {"y"}}}>>);

struct Filled { char const* p[3]; };
static_assert(same<Tag<Filled{{foo}}>, Tag<Filled{{"foo"}}>>);
static_assert(!same<Tag<Filled{{foo}}>, Tag<Filled{{foo, foo}}>>);

struct VoidPtr { void const* p; };
static_assert(same<Tag<VoidPtr{foo}>, Tag<VoidPtr{"foo"}>>);
static_assert(!same<Tag<VoidPtr{foo}>, Tag<VoidPtr{"bar"}>>);
static_assert(!same<Tag<VoidPtr{foo}>, Tag<VoidPtr{foo + 1}>>);

struct ArrayPtr { char const (*p)[4]; };
static_assert(same<Tag<ArrayPtr{&"foo"}>, Tag<ArrayPtr{&"foo"}>>);
static_assert(!same<Tag<ArrayPtr{&"foo"}>, Tag<ArrayPtr{&"bar"}>>);

struct ArrayRef { char const (&r)[4]; };
static_assert(same<Tag<ArrayRef{"foo"}>, Tag<ArrayRef{"foo"}>>);
static_assert(!same<Tag<ArrayRef{"foo"}>, Tag<ArrayRef{"bar"}>>);

struct CharRef { char const& r; };
static_assert(same<Tag<CharRef{foo[1]}>, Tag<CharRef{"foo"[1]}>>);
static_assert(!same<Tag<CharRef{foo[1]}>, Tag<CharRef{foo[2]}>>);

union Union { int i; void const* p; };
static_assert(same<Tag<Union{.p = foo}>, Tag<Union{.p = "foo"}>>);
static_assert(!same<Tag<Union{.p = foo}>, Tag<Union{.p = "bar"}>>);

struct Derived : VoidPtr { };
static_assert(same<Tag<Derived{{foo}}>, Tag<Derived{{"foo"}}>>);
static_assert(!same<Tag<Derived{{foo}}>, Tag<Derived{{"bar"}}>>);

// Named arrays keep their own identity.
constexpr char named[] = "foo";
static_assert(!same<Tag<VoidPtr{named}>, Tag<VoidPtr{"foo"}>>);

// Only 'char' literals have a defined identity.
struct Wide { wchar_t const* p; };
struct U8 { char8_t const* p; };
struct U16 { char16_t const* p[1]; };
struct U32 { char32_t const (&r)[4]; };
template <char8_t const* P> struct U8Ptr { };

Tag<Wide{L"foo"}> t1;      // expected-error {{pointer or reference to string literal of type 'const wchar_t[4]' (not an array of 'const char') is not allowed in a template argument}}
Tag<U8{u8"foo"}> t2;       // expected-error {{string literal of type 'const char8_t[4]'}}
Tag<U16{{u"foo"}}> t3;     // expected-error {{string literal of type 'const char16_t[4]'}}
Tag<U32{U"foo"}> t4;       // expected-error {{string literal of type 'const char32_t[4]'}}
Tag<VoidPtr{L"foo"}> t5;   // expected-error {{string literal of type 'const wchar_t[4]'}}
U8Ptr<u8"foo"> t6;         // expected-error {{string literal of type 'const char8_t[4]'}}

// ... but named arrays of those types are fine, as is not pointing at all.
constexpr wchar_t wide[] = L"foo";
Tag<Wide{wide}> t7;
Tag<Wide{nullptr}> t8;

// The error is a substitution failure.
template <class T> constexpr bool usable = requires { typename Tag<T{L"foo"}>; };
static_assert(!usable<Wide>);
static_assert(!usable<VoidPtr>);
