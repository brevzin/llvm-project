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

// std::meta::list_builder: appending, delimiting, and empty().

#include <meta>

using std::meta::list_builder;
using std::meta::token_sequence;

// A fresh builder is empty, with or without a delimiter.
static_assert(list_builder().empty());
static_assert(list_builder(^^{ , }).empty());

// Appending an empty token sequence is skipped, so the builder stays empty.
static_assert([] {
  list_builder l(^^{ , });
  l += token_sequence();
  l += ^^{};
  return l.empty() && token_sequence(l).empty();
}());

// Appending a sequence or a single token makes it non-empty.
static_assert([] {
  list_builder l(^^{ , });
  l += ^^{ a };
  return !l.empty();
}());
static_assert([] {
  list_builder l;
  l += (^^{ a })[0];
  return !l.empty();
}());

// The delimiter goes between elements, not before the first.
static_assert([] {
  list_builder l(^^{ , });
  l += ^^{ a };
  l += token_sequence();
  l += ^^{ b c };
  l += (^^{ d })[0];
  token_sequence ts = l;
  return ts.size() == 6 && ts.find(^^{ a , b c , d }) == 0;
}());

// The typical use: emit something different when nothing was collected.
template <class... Ts> __macro sizes() {
  list_builder l(^^{ + });
  ((l += ^^{ sizeof(\(^^Ts)) }), ...);
  if (l.empty())
    return ^^{ 0 };
  return ^^{ \(l) };
}
static_assert(sizes!<>() == 0);
static_assert(sizes!<char>() == 1);
static_assert(sizes!<char, short>() == 1 + sizeof(short));

int main() {}
