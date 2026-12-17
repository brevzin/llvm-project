//===----------------------------------------------------------------------===//
//
// Copyright 2026 Bloomberg Finance L.P.
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// UNSUPPORTED: c++03 || c++11 || c++14 || c++17 || c++20 || c++23
// ADDITIONAL_COMPILE_FLAGS: -freflection -std=c++2d

// P2758: std::constexpr_print_str / constexpr_warning_str /
// consteval_error_str, and their interaction with expression macros. A
// consteval_error_str ends the evaluation, and makes the program ill-formed:
// it is reported once, and the expression isn't diagnosed again as
// non-constant. It is [[noreturn]] and consteval: a constexpr function calls
// it under 'if consteval'. In a macro body it means the macro produces no
// expansion, so during substitution the invocation is an invalid expression
// (a requires-expression evaluates to false), while a plain use reports the
// macro's message.

#include <debugging>
#include <meta>
#include <string_view>

using namespace std::string_view_literals;

// --- the library facade, outside of macros -------------------------------

constexpr int reject_zero(int a) {
  if consteval {
    if (a == 0)
      std::consteval_error_str("reject-zero", "can't call with a == 0"); // expected-error@*:* {{constexpr message with tag 'reject-zero': can't call with a == 0}}
  }
  return a;
}

constexpr int ok = reject_zero(2);
constexpr int bad = reject_zero(0); // the error is emitted, and nothing else
static_assert(bad == 0);            // 'bad' is invalid: not diagnosed again
int at_runtime(int i) { return reject_zero(i); } // no effect at runtime

// Nothing after the error is evaluated.
consteval bool stops() {
  std::constexpr_print_str("before"); // expected-note@*:* {{constexpr message: before}}
  std::consteval_error_str("stop", "stopped here"); // expected-error@*:* {{constexpr message with tag 'stop': stopped here}}
  std::constexpr_print_str("after");
  std::consteval_error_str("stop", "not reached");
}
static_assert(stops());

// [[noreturn]]: a function needs nothing after the call, on that path.
consteval int positive(int a) {
  if (a > 0)
    return a;
  std::consteval_error_str("positive", "not positive"); // expected-error@*:* {{constexpr message with tag 'positive': not positive}}
}
static_assert(positive(1) == 1);
constexpr int not_positive = positive(0);

// Outside 'if consteval', a call in a constexpr function is an immediate
// invocation with constant arguments, so it is evaluated where it is written.
constexpr int unguarded(int a) {
  if (a == 0)
    std::consteval_error_str("unguarded", "evaluated here"); // expected-error@*:* {{constexpr message with tag 'unguarded': evaluated here}}
  return a;
}

constexpr bool warn_odd(int a) {
  if (a % 2 == 1)
    std::constexpr_warning_str("odd-argument", u8"argument is odd"); // expected-warning@*:* {{constexpr message with tag 'odd-argument': argument is odd}}
  return true;
}
static_assert(warn_odd(2));
static_assert(warn_odd(3));

constexpr bool say() {
  std::constexpr_print_str("hello from constant evaluation"sv); // expected-note@*:* {{constexpr message: hello from constant evaluation}}
  return true;
}
static_assert(say());

// The tag is validated at construction.
constexpr bool bad_tag() {
  std::constexpr_warning_str("no spaces", "x"); // expected-error {{is not a constant expression}} expected-note@*:* {{tag of a constexpr message may only contain letters, digits, '_', '-', and '='}}
  return true;
}

// A token carries its own location through slices and macro parameters.
constexpr auto input = ^^{ first
  second // expected-error {{constexpr message: bad second token}}
};
consteval { std::consteval_error_at(input.subseq(1).front(), u8"bad second token"); }

__macro require_name(std::meta::token_sequence tokens) { // expected-note {{in call to}}
  if (!is_identifier(tokens[1]))
    std::consteval_error_at(tokens[1], "expected a name");
  return ^^{ 1 };
}
constexpr int good_name = require_name!(first name);
int bad_name = require_name!(first
    123); // expected-error {{constexpr message: expected a name}}

// A located error still participates in substitution failure.
template <class T>
__macro accepts_int(T&& x, std::meta::token_sequence where) {
  if constexpr (!std::is_same_v<std::remove_cvref_t<T>, int>)
    std::consteval_error_at(where.front(), "expected int");
  return ^^{ $x };
}
template <class T>
concept accepted = requires(T t) { accepts_int!(t, here); };
static_assert(accepted<int> && !accepted<double>);

// --- explicit failure in an expression macro ------------------------------

template <class T>
__macro int_only(T&& x) { // expected-note {{in call to}}
  if constexpr (!std::is_same_v<std::remove_cvref_t<T>, int>)
    std::consteval_error_str("int-only", "only int is supported"); // expected-note@*:* {{constexpr message with tag 'int-only': only int is supported}}
  // Reached only for int_only!(1) (once): an error ends the evaluation.
  std::constexpr_print_str("int-only expanded"); // expected-note@*:* {{constexpr message: int-only expanded}}
  return ^^{ \(x) };
}

int a = int_only!(1);
long b = int_only!(1L); // expected-error {{expression macro 'int_only<long>' reported an error}}

template <class T>
concept can_int_only = requires(T t) { int_only!(t); };

static_assert(can_int_only<int>);
static_assert(!can_int_only<long>);   // explicit failure -> unsatisfied
static_assert(!can_int_only<double>); // ...in any specialization
