// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17, c++20, c++23

#include <variant>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Var = std::variant<int, std::vector<int>>;

namespace [[clang::lifetime_checked]] app {
// Peter Dimov's example: all effects come from the invocation argument,
// not the visitor's captures.
void f(Var& v, int& x) {
  v.visit([](auto& e) {
    if constexpr (requires { e.clear(); })
      e.clear();
  });
  ++x; // expected-note {{borrow must survive the callback for this use}}
}

void conflict() {
  Var v;
  auto& w = v.emplace<1>();
  w.push_back(42);
  f(v, w[0]); // expected-error {{callback may invalidate a borrow used after invocation}}
}

void owner_first() {
  std::variant<std::vector<int>, int> v;
  v.visit([](auto& e) {
    if constexpr (requires { e.clear(); })
      e.clear();
  });
}

void independent() {
  Var v;
  auto& w = v.emplace<1>();
  w.push_back(42);
  int x = 0;
  f(v, x);
  w.push_back(x); // w itself survives
}

void integer_arm() {
  Var v;
  auto& n = v.emplace<0>();
  f(v, n); // n is in v, but not in the vector's allocation
}

void before(Var& v, int& x) {
  ++x;
  v.visit([](auto& e) {
    if constexpr (requires { e.clear(); })
      e.clear();
  });
}

void continuation() {
  Var v;
  auto& w = v.emplace<1>();
  w.push_back(42);
  int& x = w[0];
  before(v, x); // expected-note {{borrow invalidated here}}
  ++x; // expected-error {{use of invalidated borrow}}
}

void observe(const Var& v) { v.visit([](auto&) {}); }

void no_invalidation() {
  Var v;
  auto& w = v.emplace<1>();
  w.push_back(42);
  int& x = w[0];
  observe(v);
  v.visit([](auto& e) {
    if constexpr (requires { e[0]; })
      ++e[0];
  });
  ++x;
}

void replace() {
  Var v;
  auto& w = v.emplace<1>();
  w.push_back(42);
  int& x = w[0];
  auto& n = v.emplace<0>(); // expected-note {{borrow invalidated here}}
  ++n;
  ++x; // expected-error {{use of invalidated borrow}}
}

void captured() {
  Var v;
  int x = 0;
  v.visit([&](auto&) { ++x; }); // expected-error {{expected a captureless generic visitor}}
}

void unsupported_arguments() {
  Var v;
  v.emplace<1>(5); // expected-error {{has no verified lifetime contract}}
}

struct [[clang::owns(items, int)]] Unchecked {
  Unchecked();
};
void unknown_first() {
  std::variant<Unchecked, int> v; // expected-error {{has no verified lifetime contract}}
}
void unknown_construction() {
  std::variant<int, Unchecked> v;
  v.emplace<1>(); // expected-error {{has no verified lifetime contract}}
}

struct UnknownCleanup {
  ~UnknownCleanup();
};
void unknown_cleanup() {
  std::variant<int, UnknownCleanup> v; // expected-error {{owner destruction is not known to be confined}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
