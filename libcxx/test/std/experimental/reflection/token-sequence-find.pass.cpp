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

// token_sequence::find, balanced_find, split_at, and balanced_split_at, each
// taking a token sequence, a token, or a punctuator.

#include <meta>

using std::meta::punctuator;
using std::meta::token;
using std::meta::token_sequence;

constexpr auto npos = token_sequence::npos;

// ---------------------------------------------------------------- find ----

constexpr token_sequence ts = ^^{ a + b : c + d };
//                                0 1 2 3 4 5 6

// A punctuator, a token, or a one-token sequence.
static_assert(ts.find(punctuator::plus) == 1);
static_assert(ts.find(^^{ + }) == 1);
static_assert(ts.find((^^{ + })[0]) == 1);
static_assert(ts.find(ts[3]) == 3);

// From a position.
static_assert(ts.find(punctuator::plus, 2) == 5);
static_assert(ts.find(punctuator::plus, 6) == npos);
static_assert(ts.find(punctuator::plus, 7) == npos);   // at the end
static_assert(ts.find(punctuator::plus, 100) == npos); // past it

// Not there.
static_assert(ts.find(punctuator::minus) == npos);
static_assert(ts.find(^^{ e }) == npos);
static_assert(token_sequence().find(punctuator::plus) == npos);

// Identifiers, keywords, and literals compare by spelling.
static_assert(ts.find(^^{ c }) == 4);
static_assert(ts.find(std::meta::id("d")) == 6);
static_assert((^^{ int x = 42; return 42; }).find(^^{ return }) == 5);
static_assert((^^{ int x = 42; return 42; }).find(^^{ 42 }, 4) == 6);
static_assert((^^{ f("x") + f("y") }).find(^^{ "y" }) == 7);

// A sequence: all of its tokens, in order.
static_assert(ts.find(^^{ : c }) == 3);
static_assert(ts.find(^^{ c + d }) == 4);
static_assert(ts.find(^^{ + c }) == npos);
static_assert(ts.find(^^{ c + d e }) == npos);         // runs off the end
static_assert((^^{ else else if }).find(^^{ else if }) == 1);

// The empty sequence occurs anywhere.
static_assert(ts.find(token_sequence()) == 0);
static_assert(ts.find(token_sequence(), 3) == 3);
static_assert(ts.find(token_sequence(), 7) == 7);
static_assert(ts.find(token_sequence(), 8) == npos);

// A value-initialized token represents no token, not an empty sequence.
static_assert(ts.find(token{}) == npos);
static_assert(ts.balanced_find(token{}) == npos);
static_assert(ts.split_at(token{}).first == ts);
static_assert(ts.split(token{}) == std::vector<token_sequence>{ts});

// A digraph or alternative token is the same punctuator as its primary
// spelling.
static_assert((^^{ x <% y %> }).find(punctuator::left_brace) == 1);
static_assert((^^{ x <% y %> }).find((^^{ { } })[1]) == 3);
static_assert((^^{ a and b }).find(punctuator::ampersand_ampersand) == 1);
// Token and sequence arguments match by identity even for one punctuator.
static_assert(^^{ a && b }.find(^^{ and }) == npos);
static_assert(^^{ a and b }.find(^^{ && }[0]) == npos);
static_assert(^^{ a and b }.balanced_find(^^{ && }) == npos);
static_assert(^^{ a and b }.contains(^^{ and }));
static_assert(!^^{ a and b }.contains(^^{ && }));
static_assert(^^{ a and b }.split(^^{ && }).size() == 1);
static_assert(^^{ a and b }.split(punctuator::ampersand_ampersand).size() == 2);

// A longer sequence matches by spelling, in either direction.
static_assert((^^{ a && b }).find(^^{ and b }) == npos);
static_assert((^^{ a and b }).find(^^{ && b }) == npos);
static_assert((^^{ a and b }).find(^^{ and b }) == 1);

// Annotation tokens (interpolated values) compare as tokens_equal does.
constexpr int one = 1;
static_assert((^^{ f(\(one), \(2)) }).find(^^{ \(1) }) == 2);
static_assert((^^{ f(\(one), \(2)) }).find(^^{ \(2) }) == 4);
static_assert((^^{ f(\(one), \(2)) }).find(^^{ \(3) }) == npos);

// ------------------------------------------------------- balanced_find ----

constexpr token_sequence nested = ^^{ f ( a , b ) , [ c , d ] , { e , g } , h };
//                                    0 1 2 3 4 5 6 7 8 9 10 11 12 ...

// Only outside brackets.
static_assert(nested.find(punctuator::comma) == 3);
static_assert(nested.balanced_find(punctuator::comma) == 6);
static_assert(nested.balanced_find(punctuator::comma, 7) == 12);
static_assert(nested.balanced_find(^^{ , }, 13) == 18);
static_assert(nested.balanced_find(^^{ h }) == 19);
static_assert(nested.balanced_find(^^{ c }) == npos);

// From inside a group: within it, ending at its closer.
static_assert(nested.balanced_find(punctuator::comma, 2) == 3);
static_assert(nested.balanced_find(punctuator::comma, 4) == npos);
static_assert(nested.balanced_find(^^{ h }, 2) == npos);

// A mismatched closer also ends a balanced search. A macro can assemble
// incomplete groups from separately captured tokens.
static_assert(std::meta::tokenize("( ] ,").balanced_find(punctuator::comma) == npos);
static_assert(std::meta::tokenize("[ ( ] ) ,").balanced_find(punctuator::comma) == npos);

// Just after an opener, its closer.
static_assert(nested.balanced_find(punctuator::right_paren, 2) == 5);
static_assert(nested.balanced_find(punctuator::right_square, 8) == 11);
static_assert((^^{ ( ( x ) y ) z }).balanced_find(punctuator::right_paren, 1) ==
              5);

// An opener itself, at the top level.
static_assert(nested.balanced_find(punctuator::left_square) == 7);
static_assert(nested.balanced_find(punctuator::left_paren, 2) == npos);

// Splices nest too; <> doesn't.
static_assert((^^{ [: c ? x : y :] : r }).balanced_find(punctuator::colon) ==
              7);
static_assert((^^{ A<b, c> , d }).balanced_find(punctuator::comma) == 3);

// A sequence counts where it starts at the top level.
static_assert((^^{ ( a b ) a b }).balanced_find(^^{ a b }) == 4);
static_assert((^^{ ( ) a }).balanced_find(^^{ ( ) }) == 0);

// ------------------------------------------------------------ split_at ----

consteval bool splits(std::pair<token_sequence, token_sequence> p,
                      token_sequence first, token_sequence second) {
  return p.first == first && p.second == second;
}

static_assert(splits(ts.split_at(punctuator::colon), ^^{ a + b }, ^^{ c + d }));
static_assert(splits(ts.split_at(^^{ : }), ^^{ a + b }, ^^{ c + d }));
static_assert(splits(ts.split_at(ts[3]), ^^{ a + b }, ^^{ c + d }));
static_assert(splits(ts.split_at(^^{ b : c }), ^^{ a + }, ^^{ + d }));

// The first occurrence.
static_assert(splits(ts.split_at(punctuator::plus), ^^{ a }, ^^{ b : c + d }));

// None: everything, then nothing (as when the separator ends the sequence).
static_assert(splits(ts.split_at(punctuator::minus), ts, token_sequence()));
static_assert(splits(ts.split_at(^^{ d }), ^^{ a + b : c + }, token_sequence()));
static_assert(splits(token_sequence().split_at(punctuator::colon),
                     token_sequence(), token_sequence()));

// At the start.
static_assert(splits(ts.split_at(^^{ a }), token_sequence(), ^^{ + b : c + d }));

// --------------------------------------------------- balanced_split_at ----

// A range-for header: the declaration has no top-level ':'; the range may.
constexpr token_sequence header = ^^{ auto [k, v] : c ? m : n };
static_assert(splits(header.balanced_split_at(punctuator::colon),
                     ^^{ auto [k, v] }, ^^{ c ? m : n }));
static_assert(splits(header.balanced_split_at(^^{ : }),
                     ^^{ auto [k, v] }, ^^{ c ? m : n }));
static_assert(splits(header.balanced_split_at(header[6]),
                     ^^{ auto [k, v] }, ^^{ c ? m : n }));

static_assert(splits(nested.balanced_split_at(punctuator::comma),
                     ^^{ f(a, b) }, ^^{ [c, d], {e, g}, h }));
static_assert(splits(nested.balanced_split_at(^^{ , h }),
                     ^^{ f(a, b), [c, d], {e, g} }, token_sequence()));

// None at the top level.
static_assert(splits((^^{ f(a, b) }).balanced_split_at(punctuator::comma),
                     ^^{ f(a, b) }, token_sequence()));

// ----------------------------------------- contains / balanced_contains ---

static_assert(ts.contains(punctuator::colon));
static_assert(ts.contains(^^{ b : c }));
static_assert(ts.contains(ts[1]));
static_assert(!ts.contains(punctuator::minus));
static_assert(!token_sequence().contains(punctuator::plus));

static_assert(nested.contains(punctuator::comma));
static_assert(nested.balanced_contains(punctuator::comma));
static_assert(nested.contains(^^{ c }));
static_assert(!nested.balanced_contains(^^{ c }));
static_assert(nested.balanced_contains(^^{ h }));

// --------------------------------------------- starts_with / ends_with ----

static_assert(ts.starts_with(^^{ a + b }));
static_assert(ts.starts_with(ts[0]));
static_assert((^^{ + a }).starts_with(punctuator::plus));
static_assert((^^{ <% x %> }).starts_with(punctuator::left_brace));
static_assert(!ts.starts_with(^^{ b }));
static_assert(!token_sequence().starts_with(punctuator::plus));
static_assert(token_sequence().starts_with(token_sequence()));

static_assert(ts.ends_with(^^{ c + d }));
static_assert(ts.ends_with(ts[6]));
static_assert((^^{ a + }).ends_with(punctuator::plus));
static_assert((^^{ <% x %> }).ends_with(punctuator::right_brace));
static_assert(!ts.ends_with(^^{ c }));
static_assert(!token_sequence().ends_with(punctuator::plus));
static_assert(token_sequence().ends_with(token_sequence()));

// ----------------------------------------- remove_prefix / remove_suffix --

consteval bool test_remove() {
  token_sequence s = ^^{ a + b : c + d };
  s.remove_prefix(2);
  if (s != ^^{ b : c + d })
    return false;
  s.remove_suffix(2);
  if (s != ^^{ b : c })
    return false;
  return true;
}
static_assert(test_remove());

// ---------------------------------------------------------- consumption ---

consteval bool consume() {
  auto s = ^^{ a and b (c; d) ; ; e :: f };
  if (s.consume_prefix(^^{ b }) || s.consume_prefix(^^{ }) ||
      !s.consume_prefix(ts[0]) || s.consume_prefix(^^{ && }) ||
      !s.consume_prefix(punctuator::ampersand_ampersand))
    return false;
  auto before = s.consume_until(punctuator::semicolon);
  if (!before || *before != ^^{ b (c; d) })
    return false;
  auto empty = s.consume_until(^^{ ; }[0]);
  if (!empty || !empty->empty())
    return false;
  if (s.consume_until(^^{ }) || s.consume_until(punctuator::comma) ||
      s != ^^{ e :: f })
    return false;
  return s.consume_until(^^{ :: f }) == ^^{ e } && s.empty();
}
static_assert(consume());

static_assert([]() consteval {
  auto s = ^^{ std::pair<A, B>, c };
  return s.consume_until(punctuator::comma, {.angles = true}) ==
             ^^{ std::pair<A, B> } && s == ^^{ c };
}());

static_assert([]() consteval {
  auto s = ^^{ { f(a, [b], {c}) } () [: x :] [y] tail };
  if (s.consume_group(punctuator::left_square) ||
      s.consume_group(punctuator::left_brace) != ^^{ f(a, [b], {c}) })
    return false;
  auto empty = s.consume_group(punctuator::left_paren);
  return empty && empty->empty() &&
         s.consume_group(punctuator::left_splice) == ^^{ x } &&
         s.consume_group(punctuator::left_square) == ^^{ y } && s == ^^{ tail };
}());

static_assert([]() consteval {
  auto s = std::meta::tokenize("( a [b) ]");
  auto saved = s;
  return !s.consume_group(punctuator::left_paren) && s == saved;
}());

// ----------------------------------------------- split / balanced_split ---

static_assert(token_sequence().split(punctuator::comma).empty());
static_assert(token_sequence().balanced_split(punctuator::comma).empty());

static_assert((^^{ a, b, c }).split(punctuator::comma) ==
              std::vector<token_sequence>{^^{ a }, ^^{ b }, ^^{ c }});
static_assert((^^{ a, b, c }).split(^^{ , }) ==
              std::vector<token_sequence>{^^{ a }, ^^{ b }, ^^{ c }});
static_assert((^^{ a, b, c }).split((^^{ , })[0]) ==
              std::vector<token_sequence>{^^{ a }, ^^{ b }, ^^{ c }});

// Trailing and leading separators preserve empty parts.
static_assert((^^{ a, }).split(punctuator::comma) ==
              std::vector<token_sequence>{^^{ a }, token_sequence()});
static_assert((^^{ , a }).split(punctuator::comma) ==
              std::vector<token_sequence>{token_sequence(), ^^{ a }});

// Multi-token separator, no match, and empty separator.
static_assert((^^{ a :: b :: c }).split(^^{ :: }) ==
              std::vector<token_sequence>{^^{ a }, ^^{ b }, ^^{ c }});
static_assert((^^{ a + b }).split(punctuator::comma) ==
              std::vector<token_sequence>{^^{ a + b }});
static_assert((^^{ a, b }).split(token_sequence()) ==
              std::vector<token_sequence>{^^{ a, b }});

// Balanced split ignores nested separators.
static_assert(nested.balanced_split(punctuator::comma) ==
              std::vector<token_sequence>{^^{ f(a, b) }, ^^{ [c, d] },
                                          ^^{ {e, g} }, ^^{ h }});
static_assert(nested.balanced_split(^^{ , }) ==
              std::vector<token_sequence>{^^{ f(a, b) }, ^^{ [c, d] },
                                          ^^{ {e, g} }, ^^{ h }});
static_assert((^^{ f(a, b) }).balanced_split(punctuator::comma) ==
              std::vector<token_sequence>{^^{ f(a, b) }});

// -------------------------------------------- balanced_options{.angles} ---

// Nested template-ids, '>>' closing two '<'s, and comparisons/shifts inside
// parentheses not closing '<'.
constexpr token_sequence param_list =
    ^^{ std::pair<int, std::vector<int>> p, std::array<int, (1 > 0 ? 2 : 3)> a, int x = (1 >> 1) };

static_assert(param_list.balanced_split(punctuator::comma, {.angles = true}) ==
              std::vector<token_sequence>{
                  ^^{ std::pair<int, std::vector<int>> p },
                  ^^{ std::array<int, (1 > 0 ? 2 : 3)> a },
                  ^^{ int x = (1 >> 1) }});

static_assert((^^{ A<b, c> , d }).balanced_find(punctuator::comma, {.angles = true}) == 6);
static_assert((^^{ A<b, c> , d }).balanced_find(punctuator::comma, 2, {.angles = true}) == 3);
static_assert((^^{ A<b, c> , d }).balanced_find(punctuator::comma, 4, {.angles = true}) == npos);
static_assert((^^{ A<b, c> , d }).balanced_find(punctuator::greater, 2, {.angles = true}) == 5);

static_assert((^^{ std::tuple<int...> t }).balanced_contains(punctuator::ellipsis));
static_assert(!(^^{ std::tuple<int...> t }).balanced_contains(punctuator::ellipsis, {.angles = true}));
static_assert((^^{ std::tuple<int...> ... ts }).balanced_contains(punctuator::ellipsis, {.angles = true}));

static_assert(splits(
    (^^{ std::pair<int, int> p = {1, 2} }).balanced_split_at(punctuator::equals, {.angles = true}),
    ^^{ std::pair<int, int> p }, ^^{ {1, 2} }));

int main() {}
