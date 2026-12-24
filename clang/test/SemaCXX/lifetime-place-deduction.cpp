// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(items, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &front();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};

namespace [[clang::lifetime_checked]] app {
void after(Buffer &b, int &x) { // inspect-remark {{destroys(b.items), survives(x, destroys(b.items))}}
  b.clear();
  ++x; // expected-note {{dependency must still be valid for this use}}
}
void before(Buffer &b, int &x) { // inspect-remark {{destroys(b.items)}}
  ++x;
  b.clear();
}
int relay(int &x, Buffer &b) { // inspect-remark {{destroys(b.items), survives(x, destroys(b.items))}}
  after(b, x);
  return 0;
}
void calls() {
  Buffer a, b;
  relay(a.front(), b);
  relay(a.front(), a); // expected-error {{argument may be invalidated before use}}
}
void continuation() {
  Buffer a;
  int &old = a.front();
  before(a, old); // expected-note {{dependency invalidated here}}
  ++old; // expected-error {{use of invalidated dependency}}
}

// No path uses x after the kill, despite the textual order.
void exclusive(Buffer &b, int &x, bool c) {
  if (c) b.clear();
  else ++x;
}
void allowed() {
  Buffer b;
  exclusive(b, b.front(), false);
}

// A back edge turns a last use into a use after invalidation.
void loop(Buffer &b, int &x, int n) {
  while (n--) {
    ++x; // expected-note {{dependency must still be valid for this use}}
    b.clear();
  }
}
void repeated() {
  Buffer b;
  loop(b, b.front(), 2); // expected-error {{argument may be invalidated before use}}
}

// An earlier kill cannot invalidate a new loan taken through an alias.
void refresh(Buffer &a, Buffer &b) {
  a.clear();
  int &x = b.front();
  ++x;
}
void fresh() {
  Buffer b;
  refresh(b, b);
}

int &first(int &x, int &) { return x; } // inspect-remark {{returns_from(x)}}
int &either(bool c, int &x, int &y) { return c ? x : y; } // inspect-remark {{returns_from(x, y)}}
[[clang::returns_from(x, y)]]
int &either_explicit(bool c, int &x, int &y) { return c ? x : y; }
int &reference(int &x) {
  int y = 0;
  return first(x, y);
}
int &either_escape(bool c, int &x) {
  int y = 0;
  return either_explicit(c, x, y); // expected-error {{result dependency is not covered}}
}
struct Owner {
  Buffer a, b;
  int &read() { return a.front(); } // inspect-remark {{returns_from(this.a.items)}}
  void reset() { b.clear(); } // inspect-remark {{destroys(this.b.items)}}
};
int sibling(Owner &o) {
  int &x = o.read();
  o.reset();
  return x;
}

bool equal(int *p, int *q) { return p == q; } // inspect-remark {{same_sequence(p, q)}}
void mismatch() {
  int x = 1, y = 2;
  equal(&x, &y); // expected-error {{cannot prove arguments belong to the same sequence}}
}

[[clang::disjoint(a, b)]] void distinct(int &a, int &b) {}
void swap_args(int &x, int &y) { distinct(y, x); } // inspect-remark {{disjoint(y, x)}}
void clash() {
  int x = 0;
  swap_args(x, x); // expected-error {{cannot prove arguments are disjoint}}
}

[[clang::lifetime_checked]] void fixed(Buffer &b) {
  int n = 0;
  before(b, n); // expected-error {{invalidation is not covered}}
}
void cycle(Buffer &b) { cycle(b); } // expected-error {{recursive or invalid inferred lifetime contract}}
} // namespace app
