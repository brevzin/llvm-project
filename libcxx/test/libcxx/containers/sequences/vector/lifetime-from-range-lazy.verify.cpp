// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17, c++20
// ADDITIONAL_COMPILE_FLAGS: -Wno-dangling-gsl

#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using V = std::vector<int>;
using Words = std::vector<std::string>;
using Views = std::vector<std::string_view>;
namespace views = std::views;

namespace [[clang::lifetime_checked]] app {
// The elements of words are lvalues. Those of copies are new strings.
char lvalues() {
  Words words;
  words.emplace_back("hello");
  auto copies = words | views::transform([](const std::string& s) { return s; });
  Views a(std::from_range, words);
  Words b(std::from_range, copies);
  char c = a[0][0];
  words.clear();
  return c + b[0][0];
}
char temporaries() {
  Words words;
  words.emplace_back("hello");
  auto copies = words | views::transform([](const std::string& s) { return s; });
  Views b(std::from_range, copies); // expected-error {{stored dependency refers to a temporary element of the range}}
  return b[0][0];
}

// References and views both lead back to the original characters.
Views references(const Words& words) {
  return Views(std::from_range, words | views::transform([](auto& s) -> auto& { return s; }));
}
Views tails(const Words& words) {
  auto tail = words | views::transform([](std::string_view s) { return s.substr(1); });
  return Views(std::from_range, tail);
}
char references() {
  Words words{"hello"};
  auto a = references(words);
  auto b = tails(words);
  char c = a[0][0] + b[0][0];
  words[0].clear(); // expected-note {{dependency invalidated here}}
  return c + b[0][0]; // expected-error {{use of invalidated dependency}}
}
char descriptors() {
  std::string s = "hello";
  Views v{s};
  Views a(std::from_range, v | views::transform([](const std::string_view& x) -> const std::string_view& { return x; }));
  v.clear();
  char c = a[0][0];
  s.clear(); // expected-note {{dependency invalidated here}}
  return c + a[0][0]; // expected-error {{use of invalidated dependency}}
}
Views tokens(std::string_view s) {
  return Views(std::from_range, s | views::split(',') | views::transform([](auto part) { return std::string_view(part); }));
}
char tokens() {
  auto a = tokens("one,two");
  auto b = tokens(std::string("one,two")); // expected-note {{dependency invalidated here}}
  return a[0][0] + b[0][0]; // expected-error {{use of invalidated dependency}}
}

// The body decides. This one ignores the range and refers to a capture.
char capture() {
  V indices{0};
  Words words{"hello"};
  auto pick = indices | views::transform([&](int i) -> const std::string& { return words[i]; });
  Views a(std::from_range, pick);
  indices.clear();
  char c = a[0][0];
  words.emplace_back("world"); // expected-note {{dependency invalidated here}}
  return c + a[0][0]; // expected-error {{use of invalidated dependency}}
}
void transient() {
  Words words{"hello"};
  auto r = words | views::transform([](const std::string& s) -> std::string_view { return std::string(s); });
  Views a(std::from_range, r); // expected-error {{projection result depends on transient storage}}
}
void steal() {
  Words words{"hello"};
  auto r = words | views::transform([](std::string& s) { return std::move(s); });
  Words a(std::from_range, r); // expected-error {{deferred call must be lifetime-neutral}}
}
void append() {
  Words words{"hello"};
  Views out;
  auto r = words | views::transform([&](const std::string& s) -> const std::string& { return (out.push_back(s), s); });
  Views a(std::from_range, r); // expected-error {{deferred call must be lifetime-neutral}}
}

void other_ranges() {
  V v{1, 2};
  auto positive = [](int i) { return i > 0; };
  V a(std::from_range, views::filter(v, positive) | views::transform([](int i) { return 2 * i; }));
  V b(std::from_range, std::span(v) | views::transform([](int i) -> long { return i; }));
  V c(std::from_range, views::all(v));
  const auto twice = v | views::transform([](int i) { return 2 * i; });
  V d(std::from_range, twice);
  v.clear();
  a[0] = b[0] + c[0] + d[0];
}
void replace() {
  Words words{"hello"};
  std::vector<V> rows{{1}};
  char& c = words[0][0];
  // Moving out of each temporary element isn't an effect on anything else.
  rows = std::vector<V>(std::from_range, rows | views::transform([](const V& v) { return v; }));
  words = Words(std::from_range, words | views::transform([](const std::string& s) { return s; })); // expected-note {{dependency invalidated here}}
  ++rows[0][0];
  ++words[0][0];
  ++c; // expected-error {{use of invalidated dependency}}
}
void read() {
  Words words{"hello"};
  auto copies = words | views::transform([](const std::string& s) { return s; });
  auto s = *copies.begin();
  const auto& extended = *copies.begin();
  std::string_view v = *copies.begin(); // expected-note {{dependency invalidated here}}
  words.clear();
  (void)(s[0] + extended[0]);
  (void)v[0]; // expected-error {{use of invalidated dependency}}
}

void stale_range() {
  Words words{"hello"};
  auto copies = words | views::transform([](const std::string& s) { return s; });
  Words other = std::move(words); // expected-note {{dependency invalidated here}}
  Words a(std::from_range, copies); // expected-error {{use of invalidated dependency}}
}
// Refers to the vector through a pointer, but the elements still expire.
char through_reference() {
  Words words{"hello"};
  auto same = [](const std::string& s) -> const std::string& { return s; };
  Views a(std::from_range, views::all(words) | views::transform(same));
  char c = a[0][0];
  words.clear(); // expected-note {{dependency invalidated here}}
  return c + a[0][0]; // expected-error {{use of invalidated dependency}}
}
void moved_reference() {
  Words words{"hello"};
  auto r = views::all(words) | views::transform([](const std::string& s) { return s; });
  Words other = std::move(words); // expected-note {{dependency invalidated here}}
  Words a(std::from_range, r); // expected-error {{use of invalidated dependency}}
}
void nested() {
  V v{1};
  auto next = [](int i) { return i + 1; };
  V a(std::from_range, v | views::transform(next) | views::transform(next)); // expected-error {{unsupported adapter composition}}
}
void owning() {
  auto same = [](const std::string& s) -> const std::string& { return s; };
  Views a(std::from_range, Words{"hello"} | views::transform(same)); // expected-error {{call to 'operator|' has no verified lifetime contract}}
}
void by_value_parameter() {
  Words words{"hello"};
  auto r = words | views::transform([](std::string s) { return s; });
  Words a(std::from_range, r); // expected-error {{unsupported parameter initialization in deferred call}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
