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
// ADDITIONAL_COMPILE_FLAGS: -std=c++2d

// Negative tests for P4341 runtime materialization:
// - Raw/leaked allocations remain ill-formed (no comptime-to-runtime leaks).
// - Ex 4 (unique_ptr<unique_ptr<int>>) remains ill-formed as constexpr.
// - constinit still requires constant initialization (no runtime operator new).

#include <memory>
#include <vector>

consteval int* leak_raw() { return new int(1); }

consteval std::vector<int> leak_side() {
  (void)new int(99);
  return {1, 2};
}

consteval std::vector<int> make_vec() { return {1, 2, 3}; }

consteval std::unique_ptr<std::unique_ptr<int>> make_nested_ptr() {
  return std::make_unique<std::unique_ptr<int>>(std::make_unique<int>(7));
}

// Ex 4 remains ill-formed as constexpr.
constexpr auto bad_nested = make_nested_ptr();
// expected-error@-1 {{constexpr variable 'bad_nested' must be initialized by a constant expression}}

// constinit forbids runtime allocation.
constinit std::vector<int> bad_constinit = make_vec();
// expected-error@-1 {{variable does not have a constant initializer}}

void f() {
  int* p = leak_raw();
  // expected-error@-1 {{call to consteval function 'leak_raw' is not a constant expression}}
  (void)p;

  std::vector<int> v = leak_side();
  // expected-error@-1 {{call to consteval function 'leak_side' is not a constant expression}}
  (void)v;
}
