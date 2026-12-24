// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(items, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &front();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
  [[clang::lifetime_checked(effects_of)]] void reset() { clear(); }
  [[clang::lifetime_checked(effects_of)]] int &first() { return front(); }
};

// Resolve overloads as usual. These wrappers have identical parameter types
// but their bodies choose different operations.
[[clang::destroys(b.items)]] void act(Buffer &b, int &) { b.clear(); }
[[clang::lifetime_checked]] void act(Buffer &, int &&) {}

[[clang::lifetime_checked(effects_of)]]
void as_lvalue(int &&x, Buffer &b) { act(b, x); }
[[clang::lifetime_checked(effects_of)]]
void as_rvalue(int &&x, Buffer &b) { act(b, static_cast<int &&>(x)); }

[[clang::destroys(b.items), clang::disjoint(x, b.items)]]
void clear_then_increment(Buffer &b, int &x) { b.clear(); ++x; }
[[clang::lifetime_checked(effects_of)]]
void reverse(int &x, Buffer &b) { clear_then_increment(b, x); }
[[clang::lifetime_checked(effects_of)]]
void relay(Buffer &b, int &x) { reverse(x, b); }

[[clang::lifetime_checked(effects_of)]]
int &pick(Buffer &a, Buffer &b) { return b.first(); }

void opaque(Buffer &);
[[clang::lifetime_checked(effects_of)]]
void wrap_opaque(Buffer &b) { opaque(b); }
[[clang::lifetime_checked(effects_of)]]
void cycle(Buffer &b) { cycle(b); }

namespace [[clang::lifetime_checked]] app {
void category() {
  Buffer b;
  int &x = b.front();
  as_rvalue(1, b);
  ++x;
  as_lvalue(1, b); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void precondition() {
  Buffer a, b;
  relay(a, b.first());
  relay(b, b.first()); // expected-error {{cannot prove arguments are disjoint}}
}
void origin() {
  Buffer a, b;
  int &x = pick(a, b);
  a.reset();
  ++x;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
[[clang::lifetime_checked]] void undeclared(Buffer &b) {
  b.reset(); // expected-error {{invalidation is not covered by the function contract}}
}
void unknown() {
  Buffer b;
  wrap_opaque(b); // expected-error {{call to 'opaque' has no verified lifetime contract}}
}
void recursive() {
  Buffer b;
  cycle(b); // expected-error {{recursive lifetime projection}}
}
} // namespace app

// Projecting a call is not permission to ignore the rest of a body, a
// conversion, an effectful reference adapter or a local parameter's lifetime.
[[clang::lifetime_checked(effects_of)]] // expected-error {{expected a single forwarded call}}
void two(Buffer &b) { b.clear(); b.clear(); }
[[clang::lifetime_checked(effects_of)]] // expected-error {{expected a single forwarded call}}
void extra(Buffer &b, int &i) { act(b, ++i); }
[[clang::lifetime_checked(trusted, destroys(b.items), returns_from(b))]]
Buffer &change(Buffer &b);
[[clang::lifetime_checked(effects_of)]] // expected-error {{expected a single forwarded call}}
void hidden(Buffer &b) { change(b).clear(); }
[[clang::lifetime_checked(effects_of)]] // expected-error {{expected a single forwarded call}}
void local(Buffer &b, int i) { act(b, i); }
