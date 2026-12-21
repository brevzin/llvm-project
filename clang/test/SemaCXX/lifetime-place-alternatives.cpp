// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(values, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, destroys(this.values))]] void reset();
  [[clang::lifetime_checked(trusted, from(this.values))]] int &front();
};

// The dispatch primitive promises to invoke just the active arm. Force
// instantiation of each possible call without implementing the storage here.
template <class... Ts> struct [[clang::lifetime_alternatives]] Choice {
  template <class T> T &get();
  template <class F> [[clang::lifetime_checked(trusted, visits())]]
  void dispatch(this Choice &self, F &&f) {
    if (false)
      (f(self.template get<Ts>()), ...);
  }
  template <unsigned I, class T> [[clang::lifetime_checked(trusted, replaces())]]
  T &select();
};

using C = Choice<Buffer, int>;
[[clang::lifetime_checked(trusted, from(c.alt0))]] Buffer &buffer(C &c);
[[clang::lifetime_checked(trusted, from(c.alt1))]] int &integer(C &c);

namespace [[clang::lifetime_checked]] app {
void after(C &c, int &x) {
  c.dispatch([](auto &item) {
    if constexpr (requires { item.reset(); })
      item.reset();
  });
  ++x; // expected-note {{borrow must survive the callback for this use}}
}
void forwarded(C &c, int &x) { after(c, x); }

void conflict() {
  C c;
  forwarded(c, buffer(c).front()); // expected-error {{callback may invalidate a borrow used after invocation}}
}
void siblings() {
  C c;
  after(c, integer(c));
}

[[clang::destroys(c.alt0.values)]]
void fixed(C &c, int &x) {
  c.dispatch([](auto &item) {
    if constexpr (requires { item.reset(); })
      item.reset(); // expected-note {{borrow invalidated here}}
  });
  ++x; // expected-error {{use of invalidated borrow}}
}

void replacement() {
  Choice<int, int> c;
  auto &first = c.select<0, int>();
  auto &second = c.select<1, int>(); // expected-note {{borrow invalidated here}}
  ++second;
  ++first; // expected-error {{use of invalidated borrow}}
}

void wrong_type() {
  C c;
  c.select<0, int>(); // expected-error {{has no verified lifetime contract}}
}

void unknown(int &);
void unchecked_arm(C &c) {
  c.dispatch([](auto &item) { // expected-note {{in checked call here}}
    if constexpr (__is_same(decltype(item), int &))
      unknown(item); // expected-error {{has no verified lifetime contract}}
  });
}
} // namespace app
