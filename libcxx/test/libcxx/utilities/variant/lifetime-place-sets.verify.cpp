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

// A possible relocation in just one visitor arm is a caller obligation too.
void append(Var& v, int& x) {
  v.visit([](auto& e) {
    if constexpr (requires { e.emplace_back(1); })
      e.emplace_back(1);
  });
  ++x; // expected-note {{borrow must survive the callback for this use}}
}

void append_conflict() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  int n = 0;
  append(v, n);
  append(v, w[0]); // expected-error {{callback may invalidate a borrow used after invocation}}
}

// Both emplacements can retire either old alternative, even if the index
// doesn't change. No effect or disjointness annotations on either wrapper.
void f1(Var& v, int& x) {
  v.emplace<0>();
  ++x; // expected-note 2 {{borrow must still be valid for this use}}
}
void f2(Var& v, int& x) {
  v.emplace<1>();
  ++x; // expected-note 2 {{borrow must still be valid for this use}}
}
void from_int_1() {
  Var v;
  int& x = v.emplace<0>();
  f1(v, x); // expected-error {{argument may be invalidated before use}}
}
void from_int_2() {
  Var v;
  int& x = v.emplace<0>();
  f2(v, x); // expected-error {{argument may be invalidated before use}}
}
void from_vec_1() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f1(v, w[0]); // expected-error {{argument may be invalidated before use}}
}
void from_vec_2() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f2(v, w[0]); // expected-error {{argument may be invalidated before use}}
}
void independent_emplace() {
  Var v;
  int x = 0;
  f1(v, x);
  f2(v, x);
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

void with_arguments() {
  Var v;
  auto& first = v.emplace<1>(5);
  int n = first[0];
  auto& second = v.emplace<1>(3, n);
  ++second[0];
  int& x = v.emplace<0>(42);
  ++x;
}

void forwarded_after_destruction() {
  Var v;
  auto& old = v.emplace<1>(3, 42);
  // Even though the result is an int, forwarding delays the load.
  v.emplace<0>(old[0]); // expected-error {{construction argument may be invalidated before use}}
}

void snapshot_before_destruction() {
  Var v;
  auto& old = v.emplace<1>(3, 42);
  v.emplace<0>(old[0] + 0);
}

struct Reset {
  int saved;
  [[clang::destroys(source.elements)]]
  Reset(std::vector<int>& source, int& value) : saved(value) { source.clear(); }
  Reset(std::vector<int>&, int&& value) : saved(value) {}
};

void delegated_effects() {
  std::variant<std::monostate, Reset> v;
  std::vector<int> source{42};
  int& x = source[0];
  v.emplace<1>(source, 5);
  ++x;
  auto& reset = v.emplace<1>(source, x); // expected-note {{borrow invalidated here}}
  ++reset.saved;
  ++x; // expected-error {{use of invalidated borrow}}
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
