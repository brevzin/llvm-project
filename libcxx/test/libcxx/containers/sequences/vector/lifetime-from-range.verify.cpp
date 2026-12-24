// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17, c++20
// ADDITIONAL_COMPILE_FLAGS: -Wno-dangling-gsl

#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_iterators.h"

#if __has_cpp_attribute(_Clang::__owns__)
using V = std::vector<int>;
using Words = std::vector<std::string>;
using Views = std::vector<std::string_view>;

// Reading a const element is harmless. Reading a mutable one isn't.
struct [[clang::owns(payload, int, disjoint)]] Element {
  [[clang::lifetime_checked(trusted)]] Element();
  [[clang::lifetime_checked(trusted, destroys(x.payload))]] Element(Element& x);
  [[clang::lifetime_checked(trusted)]] Element(const Element&);
  [[clang::lifetime_checked(trusted, returns_from(this.payload))]] int& read();
};
struct Unchecked {
  Unchecked(int);
};
struct Sized {
  int* begin() const;
  int* end() const;
  std::size_t size() const;
};

namespace [[clang::lifetime_checked]] app {
V copy(const V& v) { return V(std::from_range, v); }
V copy(std::span<const int> s) { return V(std::from_range, s); }
std::vector<char> characters(std::string_view s) { return std::vector<char>(std::from_range, s); }
int independent() {
  V v{1, 2, 3};
  std::string s = "abc";
  auto a = copy(v);
  auto b = copy(std::span<const int>(v));
  auto c = characters(s);
  std::vector<long> d(std::from_range, v);
  std::vector e(std::from_range, v);
  v.clear();
  s.clear();
  return a[0] + b[0] + c[0] + static_cast<int>(d[0]) + e[0];
}

Views view(const Words& words) { return Views(std::from_range, words); }
template <class To, class From>
To convert(const From& from) {
  return To(std::from_range, from);
}
char live() {
  Words words{"hello", "world"};
  auto a = view(words);
  auto b = convert<Words>(words);
  auto c = convert<Views>(words);
  char x = a[0][0] + c[0][0];
  words.clear(); // expected-note {{dependency invalidated here}}
  x += b[0][0];
  return x + a[0][0]; // expected-error {{use of invalidated dependency}}
}
char grow() {
  Words words;
  words.emplace_back("hello");
  Views a(std::from_range, words);
  words.emplace_back("world"); // expected-note {{dependency invalidated here}}
  return a[0][0]; // expected-error {{use of invalidated dependency}}
}
// An rvalue range is still read as an lvalue: this doesn't move the strings.
char rvalue_range() {
  Words words{"hello"};
  char& c = words[0][0];
  Words copies(std::from_range, std::move(words));
  words[0].clear(); // expected-note {{dependency invalidated here}}
  ++copies[0][0];
  return c; // expected-error {{use of invalidated dependency}}
}
char temporary_range() {
  Views a(std::from_range, Words{"hello"}); // expected-note {{dependency invalidated here}}
  return a[0][0]; // expected-error {{use of invalidated dependency}}
}
char full_expression() { return Views(std::from_range, Words{"hello"})[0][0]; }
Views escape() {
  Words words{"hello"};
  return Views(std::from_range, words); // expected-error {{stored dependency escapes its source}}
}

// Copy the descriptors, along with their stored dependencies.
Views copy(const Views& v) { return Views(std::from_range, v); }
char descriptors() {
  std::string a = "a", b = "b";
  Views v{a, b};
  auto w = copy(v);
  v.clear();
  char c = w[0][0];
  b.clear(); // expected-note {{dependency invalidated here}}
  return c + w[1][0]; // expected-error {{use of invalidated dependency}}
}
char stale_descriptor() {
  std::string a = "a";
  Views v{a};
  a.clear(); // expected-note {{dependency invalidated here}}
  Views w(std::from_range, v); // expected-error {{use of invalidated dependency}}
  return w[0][0];
}
int spans() {
  std::vector<V> rows{{1}, {2}};
  std::vector<std::span<int>> a(std::from_range, rows);
  a[0][0] = 3;
  rows[0].clear(); // expected-note {{dependency invalidated here}}
  return a[0][0]; // expected-error {{use of invalidated dependency}}
}
void nested() {
  std::vector<V> rows{{1}, {2}};
  std::vector<V> a(std::from_range, rows);
  rows.clear();
  ++a[0][0];
}

void mutable_elements() {
  std::vector<Element> a{Element{}};
  int& x = a[0].read();
  const auto& source = a;
  std::vector<Element> b(std::from_range, source);
  ++x;
  std::vector<Element> c(std::from_range, a); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void unchecked_element(const V& v) {
  std::vector<Unchecked> a(std::from_range, v); // expected-error {{call to 'Unchecked' has no verified lifetime contract}}
}

// Nobody has audited this size(), or the relocating input-only path.
void unchecked_range(const Sized& s) {
  V v(std::from_range, s); // expected-error {{call to 'vector' has no verified lifetime contract}}
}
void input_only(std::ranges::subrange<cpp20_input_iterator<int*>, sentinel_wrapper<cpp20_input_iterator<int*>>>& r) {
  V v(std::from_range, r); // expected-error {{call to 'vector' has no verified lifetime contract}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
