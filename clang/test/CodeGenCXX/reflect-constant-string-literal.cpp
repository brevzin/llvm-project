//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// RUN: %clang_cc1 -std=c++2d -freflection -triple x86_64-unknown-linux-gnu -emit-llvm -o - %s | FileCheck %s

// P4340 ext: string literals are interned wherever a template argument refers
// to them, not just through direct 'char const*' members. A string literal is
// mangled as only its type, so any that is missed makes the template parameter
// objects for "foo" and "bar" silently share one symbol.

namespace std::meta {
  using info = decltype(^^::);
  namespace __define_static {
    template <class T, T... Vs>
    inline constexpr T FixedArray[sizeof...(Vs)]{Vs...};
  }
}

// CHECK-DAG: @[[FOO:_ZNSt4meta15__define_static10FixedArrayIcJLc102ELc111ELc111ELc0EEEE]] = linkonce_odr constant [4 x i8] c"foo\00"
// CHECK-DAG: @[[BAR:_ZNSt4meta15__define_static10FixedArrayIcJLc98ELc97ELc114ELc0EEEE]] = linkonce_odr constant [4 x i8] c"bar\00"

template <auto V> auto const* get() { return &V; }

struct Array { char const* p[1]; };
void const* array_foo() { return get<Array{{"foo"}}>(); }
void const* array_bar() { return get<Array{{"bar"}}>(); }
// CHECK-DAG: @_ZTAXtl5Array{{.*}}[[FOO]]{{E+}} = {{.*}}ptr @[[FOO]]
// CHECK-DAG: @_ZTAXtl5Array{{.*}}[[BAR]]{{E+}} = {{.*}}ptr @[[BAR]]

struct Nested { char const* p[2][1]; };
void const* nested() { return get<Nested{{{"foo"}, {"bar"}}}>(); }
// CHECK-DAG: @_ZTAXtl6Nested{{.*}}[[FOO]]{{.*}} = {{.*}}ptr @[[FOO]]{{.*}}ptr @[[BAR]]

struct VoidPtr { void const* p; };
void const* void_foo() { return get<VoidPtr{"foo"}>(); }
void const* void_bar() { return get<VoidPtr{"bar"}>(); }
// CHECK-DAG: @_ZTAXtl7VoidPtr{{.*}}[[FOO]]{{E+}} = {{.*}}ptr @[[FOO]]
// CHECK-DAG: @_ZTAXtl7VoidPtr{{.*}}[[BAR]]{{E+}} = {{.*}}ptr @[[BAR]]

struct ArrayPtr { char const (*p)[4]; };
void const* array_ptr_foo() { return get<ArrayPtr{&"foo"}>(); }
void const* array_ptr_bar() { return get<ArrayPtr{&"bar"}>(); }
// CHECK-DAG: @_ZTAXtl8ArrayPtr{{.*}}[[FOO]]{{E+}} = {{.*}}ptr @[[FOO]]
// CHECK-DAG: @_ZTAXtl8ArrayPtr{{.*}}[[BAR]]{{E+}} = {{.*}}ptr @[[BAR]]

struct ArrayRef { char const (&r)[4]; };
void const* array_ref_foo() { return get<ArrayRef{"foo"}>(); }
void const* array_ref_bar() { return get<ArrayRef{"bar"}>(); }
// CHECK-DAG: @_ZTAXtl8ArrayRef{{.*}}[[FOO]]{{E+}} = {{.*}}ptr @[[FOO]]
// CHECK-DAG: @_ZTAXtl8ArrayRef{{.*}}[[BAR]]{{E+}} = {{.*}}ptr @[[BAR]]

// An object returned by a customization can point into string literals too.
struct Custom { char const* p; consteval operator template() const; };
inline constexpr Custom custom_foo{"foo"}, custom_bar{"bar"};
consteval Custom::operator template() const {
  return p[0] == 'f' ? ^^custom_foo : ^^custom_bar;
}
struct HasCustom { Custom c; };
void const* has_custom_foo() { return get<HasCustom{{"foo"}}>(); }
void const* has_custom_bar() { return get<HasCustom{{"bar"}}>(); }
// CHECK-DAG: @_ZTAXtl9HasCustom{{.*}}[[FOO]]{{E+}} = {{.*}}ptr @[[FOO]]
// CHECK-DAG: @_ZTAXtl9HasCustom{{.*}}[[BAR]]{{E+}} = {{.*}}ptr @[[BAR]]
