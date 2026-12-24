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
  [[clang::lifetime_checked(trusted, returns_from(this))]] Element& operator=(const Element&);
  [[clang::lifetime_checked(trusted, returns_from(this.payload))]] int& read();
};

struct [[clang::owns(payload, int, disjoint)]] Shared {
  [[clang::lifetime_checked(trusted)]] Shared();
  [[clang::lifetime_checked(trusted, destroys(x.payload))]] Shared(const Shared& x);
  [[clang::lifetime_checked(trusted, returns_from(this.payload))]] int& read();
};

struct Unknown {
  Unknown(const Unknown&);
};

struct [[clang::owns(payload, int, disjoint)]] Assigned {
  [[clang::lifetime_checked(trusted)]] Assigned();
  [[clang::lifetime_checked(trusted)]] Assigned(const Assigned&);
  [[clang::lifetime_checked(trusted, destroys(src.payload), returns_from(this))]]
  Assigned& operator=(Assigned& src);
  [[clang::lifetime_checked(trusted, returns_from(this))]] Assigned& operator=(const Assigned&);
  [[clang::lifetime_checked(trusted, returns_from(this.payload))]] int& read();
};
struct UncheckedAssignment {
  UncheckedAssignment& operator=(const UncheckedAssignment&);
  UncheckedAssignment(const UncheckedAssignment&) = default;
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
  char good = w[1][0] + w[2][0];
  a.clear(); // expected-note {{dependency invalidated here}}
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
  auto b = a; // expected-error {{element copy depends on whether its source is const}}
  b.clear();
}
void backing_array() {
  Element e;
  int& x = e.read();
  std::vector<Element> a{e}; // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void backing_array_assignment() {
  Element e;
  std::vector<Element> a;
  int& x = e.read();
  a = {e}; // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void assignment() {
  V a{1}, b{2};
  int& old = a[0];
  int& source = b[0];
  V& fresh = (a = b); // expected-note {{dependency invalidated here}}
  ++source;
  ++fresh[0];
  ++old; // expected-error {{use of invalidated dependency}}
}
void self() {
  V a{1};
  V& alias = a;
  int& x = a[0];
  a = alias;
  ++x;
}
void deep() {
  std::vector<V> a{{1}}, b{{2}};
  int& x = a[0][0];
  a = b; // expected-note {{dependency invalidated here}}
  b.clear();
  ++a[0][0];
  ++x; // expected-error {{use of invalidated dependency}}
}
void words() {
  std::vector<std::string> a{"abc"}, b;
  b = a;
  a.clear();
  ++b[0][0];
}
void assignment_effect() {
  std::vector<Assigned> a{Assigned{}}, b{Assigned{}};
  b = a; // expected-error {{element copy depends on whether its source is const}}
}
void construction_effect() {
  std::vector<Element> a{Element{}}, b;
  b = a; // expected-error {{element copy depends on whether its source is const}}
}
void uniform_effect() {
  std::vector<Shared> a{Shared{}};
  int& x = a[0].read();
  auto b = a; // expected-note {{dependency invalidated here}}
  b.clear();
  ++x; // expected-error {{use of invalidated dependency}}
}
char assigned_views() {
  std::string a = "first", b = "second";
  Views src{a, b}, dst{"old"};
  dst = src;
  src.clear();
  char good = dst[1][0];
  a.clear(); // expected-note {{dependency invalidated here}}
  return good + dst[0][0]; // expected-error {{use of invalidated dependency}}
}
char reorder() {
  std::string a = "first", b = "second";
  Views v{a, b};
  v = {v[1], v[0]}; // Snapshot both descriptors before invalidating slots.
  char good = v[0][0];
  a.clear(); // expected-note {{dependency invalidated here}}
  return good + v[1][0]; // expected-error {{use of invalidated dependency}}
}
char reset() {
  std::string s = "abc";
  Views v{s};
  v = {};
  s.clear();
  v = {"literal"};
  return v[0][0];
}
void unchecked_assignment(std::vector<UncheckedAssignment>& dst, const std::vector<UncheckedAssignment>& src) {
  dst = src; // expected-error {{has no verified lifetime contract}}
}
void unchecked(const std::vector<Unknown>& v) {
  auto b = v; // expected-error {{has no verified lifetime contract}}
  b.clear();
}
} // namespace app
#else
// expected-no-diagnostics
#endif
