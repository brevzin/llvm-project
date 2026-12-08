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
// ADDITIONAL_COMPILE_FLAGS: -freflection -std=c++2d -Wempty-body -Wextra-semi-stmt

// RUN: %{build}
// RUN: %{exec} %t.exe

// Trailing '{ ... }' block arguments for macros: any macro whose last
// parameter is a raw token_sequence can be invoked as 'name!(args) { ... }'
// (or 'name![args] { ... }') as an alternative to 'name!(args, { ... });'.

#include <meta>
#include <cassert>
#include <string>
#include <string_view>
#include <vector>

struct TestEntry {
  std::string_view name;
  void (*fn)();
};

std::vector<TestEntry>& test_registry() {
  static std::vector<TestEntry> r;
  return r;
}

bool register_test(std::string_view name, void (*fn)()) {
  test_registry().push_back({name, fn});
  return true;
}

__macro test_case(std::string_view name, std::meta::token_sequence body) {
  auto fn = std::meta::unique_id("test");
  auto reg = std::meta::unique_id("reg");
  return ^^{
    static void \(fn)() \(body)
    static bool \(reg) = register_test(\(name), &\(fn));
  };
}

int tests_run = 0;

test_case!("alpha") {
  tests_run += 1;
}

test_case!("beta") {
  tests_run += 10;
}

// Same macro still works with the block inside the parens.
test_case!("gamma", {
  tests_run += 100;
});

// Greedy raw parameter before a trailing block (no comma-reassembly needed).
__macro pair_like(std::meta::token_sequence head, std::meta::token_sequence body) {
  return ^^{
    template <\(head)>
    struct PairLike \(body);
  };
}

pair_like!(class K, class V) {
  K first;
  V second;
}

// Statement macro with trailing block (no trailing semicolon).
__macro each_elem(std::meta::token_sequence decl, std::meta::token_sequence body) {
  return ^^{
    for (\(decl)) \(body)
  };
}

// Expression macro & member macro with trailing block.
__macro with_init(int v, std::meta::token_sequence body) {
  return ^^{ [&](int x) -> int \(body) (\(v)) };
}

struct Accum {
  int base;
  __macro apply(this Accum const& self, int delta, std::meta::token_sequence body) {
    return ^^{ [&](int x) -> int \(body) (\(self).base + \(delta)) };
  }
};

int main() {
  assert(test_registry().size() == 3);
  assert(test_registry()[0].name == "alpha");
  assert(test_registry()[1].name == "beta");
  assert(test_registry()[2].name == "gamma");
  for (auto const& e : test_registry())
    e.fn();
  assert(tests_run == 111);

  PairLike<int, std::string> p{7, "ok"};
  assert(p.first == 7 && p.second == "ok");

  std::vector<int> xs = {1, 2, 3, 4};
  int sum = 0;
  each_elem!(int x : xs) {
    sum += x;
  }
  assert(sum == 10);

  if (sum == 10)
    each_elem![int x : xs] {
      sum += x * 2;
    }
  else
    sum = -1;
  assert(sum == 30);

  int a = with_init!(5) {
    return x * x;
  };
  assert(a == 25);

  Accum acc{20};
  int b = acc.apply!(2) {
    return x * 2;
  };
  assert(b == 44);
}
