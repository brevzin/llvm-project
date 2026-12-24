// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <string>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Row = std::vector<int>;
using Rows = std::vector<Row>;
using Words = std::vector<std::string>;

namespace [[clang::lifetime_checked]] app {
void different_lifetimes() {
  Rows rows;
  auto& row = rows.emplace_back(3, 42);
  int& x = row[0];
  rows.emplace_back(); // expected-note {{dependency invalidated here}}
  ++x;
  row.clear(); // expected-error {{use of invalidated dependency}}
}

void grow(Rows& rows) { rows.reserve(32); }
void deep_kill() {
  Rows rows;
  auto& row = rows.emplace_back(3, 42);
  int& x = row[0];
  grow(rows);
  ++x;
  rows.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void inner_kill() {
  Rows rows;
  auto& row = rows.emplace_back(3, 42);
  int& x = row[0];
  rows.reserve(32);
  rows[0].clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

// Moving the whole outer allocation preserves both levels of references.
void outer_move() {
  Rows rows;
  auto& row = rows.emplace_back(3, 42);
  int& x = row[0];
  Rows other(std::move(rows));
  rows.clear();
  row[0] = 1;
  ++x;
  other.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void sso() {
  Words words;
  auto& word = words.emplace_back("hello");
  char& x = word[0];
  words.emplace_back(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void grow(Words& words) { words.reserve(32); }
void long_word() {
  Words words;
  auto& word = words.emplace_back(128, 'x');
  char& x = word[0];
  grow(words); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void direct_move() {
  std::string a = "short";
  auto& x = a[0];
  std::string b(std::move(a)); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void string_assignment() {
  std::string a(128, 'x'), b;
  auto p = a.data();
  b = std::move(a); // expected-note {{dependency invalidated here}}
  ++*p; // expected-error {{use of invalidated dependency}}
}

void stable_string_object() {
  Words words;
  auto& word = words.emplace_back("hello");
  char& x = word[0];
  Words other(std::move(words)); // does not move any strings
  ++x;
  word.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
