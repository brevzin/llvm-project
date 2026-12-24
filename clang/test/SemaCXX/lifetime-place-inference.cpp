// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(elements, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.elements))]] int &front();
  [[clang::lifetime_checked(trusted, destroys(this.elements))]] void clear();
};

namespace [[clang::lifetime_checked]] app {
auto clearer(Buffer &b) { return [&b] { b.clear(); }; } // expected-note {{dependency invalidated here}}

template <class F> void after(F fn, int &x) {
  fn();
  ++x; // expected-note 2 {{dependency must survive the callback for this use}}
}

template <class F> void before(F fn, int &x) {
  ++x;
  fn();
}

template <class F> void relay(F fn, int &x) { after(fn, x); }

void instances() {
  Buffer a, b;
  auto ca = clearer(a), cb = clearer(b);
  static_assert(__is_same(decltype(ca), decltype(cb)));
  auto copy = cb;
  after(copy, a.front());
  after(ca, a.front()); // expected-error {{callback may invalidate a dependency used after invocation}}
}

void nested() {
  Buffer a, b;
  relay(clearer(b), a.front());
  relay(clearer(a), a.front()); // expected-error {{callback may invalidate a dependency used after invocation}}
}

void continuation() {
  Buffer a, b;
  int &x = a.front(), &y = b.front();
  before(clearer(a), x); // expected-note {{dependency invalidated here}}
  ++y;
  ++x; // expected-error {{use of invalidated dependency}}
}

void stored() {
  Buffer b;
  auto fn = clearer(b);
  int &x = b.front();
  fn();
  ++x; // expected-error {{use of invalidated dependency}}
}

void captures() {
  Buffer a, b;
  int &x = a.front();
  before([&] { // expected-error {{callback may invalidate a dependency used after invocation}}
    a.clear();
    ++x; // expected-note {{dependency must survive the callback for this use}}
  }, b.front());
}

[[clang::lifetime_checked]] void fixed_empty(Buffer &a, int &x) {
  before(clearer(a), x); // expected-error {{invalidation is not covered by the function contract}}
}

[[clang::destroys(a.elements), clang::disjoint(a.elements, x)]]
void explicit_bound(Buffer &a, int &x) { after(clearer(a), x); }

// An explicit interface is not permission to silently widen it.
template <class F> [[clang::lifetime_checked]] // expected-error {{unsupported parameter type}}
void explicit_empty(F fn) { fn(); }
void test_explicit() {
  Buffer a;
  explicit_empty(clearer(a)); // expected-error {{has no verified lifetime contract}}
}

} // namespace app
