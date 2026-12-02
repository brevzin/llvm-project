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

// std::meta::injection_context() is only available in a plainly
// constant-evaluated context (consteval block or annotation callback).

#include <meta>

constexpr std::meta::info outside = std::meta::injection_context();
// expected-error@-1 {{constexpr variable 'outside' must be initialized by a constant expression}}
// expected-note@*:* {{injection_context() is only available in a plainly constant-evaluated context}}

struct S {
  static constexpr std::meta::info in_class = std::meta::injection_context();
  // expected-error@-1 {{constexpr variable 'in_class' must be initialized by a constant expression}}
  // expected-note@*:* {{injection_context() is only available in a plainly constant-evaluated context}}
};

__macro bad_macro() {
  (void)std::meta::injection_context();
  return ^^{ 0 };
}

int x = bad_macro!();
// expected-error@-1 {{expression macro 'bad_macro' did not produce a token sequence}}
// expected-note@*:* {{injection_context() is only available in a plainly constant-evaluated context}}
