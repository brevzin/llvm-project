// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17
// ADDITIONAL_COMPILE_FLAGS: -Wno-dangling-gsl

#include <string>
#include <string_view>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Views = std::vector<std::string_view>;
using V = std::vector<int>;
struct Plain { int n; };

struct [[clang::owns(payload, int, disjoint)]] Element {
  [[clang::lifetime_checked(trusted)]] Element();
  [[clang::lifetime_checked(trusted, destroys(x.payload))]] Element(Element& x);
  [[clang::lifetime_checked(trusted)]] Element(const Element&);
  [[clang::lifetime_checked(trusted, from(this.payload))]] int& read();
};

struct Unknown {
  Unknown(const Unknown&);
};

namespace [[clang::lifetime_checked]] app {
void plain() {
  Plain p{1};
  std::vector<Plain> a{p};
  auto b = a;
  b.clear();
}
void nested() {
  std::vector<V> a{{1, 2}, {3, 4}};
  auto b = a;
  a.clear();
  ++b[0][0];
  std::vector<std::string> words{"one", "two"};
  auto names = words;
  words.clear();
  ++names[1][0];
}
char views() {
  std::string a = "abc", b = "def";
  Views v{a, b, "literal"};
  auto w = v;
  v.clear();
  a.clear(); // expected-note {{dependency invalidated here}}
  char good = w[1][0] + w[2][0];
  return good + w[0][0]; // expected-error {{use of invalidated dependency}}
}
Views make(const std::string& s) { return {s, "literal"}; }
char temporary() {
  Views v{std::string("temporary")}; // expected-note {{dependency invalidated here}}
  return v.front()[0]; // expected-error {{use of invalidated dependency}}
}
Views escape() {
  std::string s = "local";
  return {s}; // expected-error {{stored dependency escapes its source}}
}
void overloaded() {
  // List construction passes const Element&. Copying a vector in this
  // implementation instead dereferences a pointer to mutable Element.
  std::vector<Element> a{Element{}};
  int& x = a[0].read();
  auto b = a; // expected-note {{dependency invalidated here}}
  b.clear();
  ++x; // expected-error {{use of invalidated dependency}}
}
void unchecked(const std::vector<Unknown>& v) {
  auto b = v; // expected-error {{has no verified lifetime contract}}
  b.clear();
}
} // namespace app
#else
// expected-no-diagnostics
#endif
