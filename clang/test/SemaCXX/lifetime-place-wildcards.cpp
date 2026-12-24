// Copyright Jump Trading LLC
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -fsyntax-only -verify=common,opaque %s
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -fsyntax-only -DCOMPLETE -verify=common,complete %s

// Same header, whether or not this TU sees B's definition. Neither wrapper
// may discard b as a source. The broad contract is always usable.
struct B;
[[clang::lifetime_checked(external)]] int &field(B &b, int &x);
[[clang::lifetime_checked(external, returns_from(x))]] int &pass(B &b, int &x);
[[clang::lifetime_checked(external, returns_from(b.any, x.any))]] int &forward(B &b, int &x);
#ifdef COMPLETE
struct B { int i; };
int &field(B &b, int &x) { return b.i; }
#endif
int &pass(B &b, int &x) {
  return field(b, x); // common-error {{result dependency is not covered}}
}
int &forward(B &b, int &x) { return field(b, x); }

namespace [[clang::lifetime_checked]] app {
#ifdef COMPLETE
int escaped() {
  int x = 0, *p = &x;
  {
    B b{1};
    p = &forward(b, x);
  } // complete-note {{dependency invalidated here}}
  return *p; // complete-error {{use of invalidated dependency}}
}
#else
[[clang::returns_from(b.i)]] // opaque-error {{invalid lifetime contract}}
int &unknown_member(B &b, int &x) { return x; }
#endif

struct Pair { int a, b; };
[[clang::lifetime_checked]] int *left(Pair &p) { return &p.a; }
int *right(Pair &p) { return &p.b; }
[[clang::returns_from(p.a)]] int *exact(Pair &p) { return &p.a; }
[[clang::returns_from(p.b)]] int *other(Pair &p) { return &p.b; }
[[clang::returns_from(p.any)]] int *pick(Pair &p, bool c) {
  return c ? &p.a : &p.b;
}

[[clang::returns_from(p.a)]] int *lie(Pair &p) {
  return &p.b; // common-error {{result dependency is not covered}}
}
[[clang::returns_from(p)]] int *not_the_object(Pair &p) {
  return &p.a; // common-error {{result dependency is not covered}}
}
[[clang::returns_from(p.a)]] int *cannot_narrow(Pair &p) {
  return left(p); // common-error {{result dependency is not covered}}
}
int different() {
  Pair p{1, 2};
  return right(p) - left(p); // common-error {{cannot prove positions belong to the same sequence}}
}
int different_exact() {
  Pair p{1, 2};
  return other(p) - exact(p); // common-error {{cannot prove positions belong to the same sequence}}
}
int identical(Pair &p) { return exact(p) - &p.a; }

[[clang::same_sequence(x, y)]] void paired(int *x, int *y) {}
void endpoints(Pair &p) {
  paired(exact(p), &p.a);
  paired(left(p), right(p)); // common-error {{cannot prove arguments belong to the same sequence}}
}
struct Nested { Pair value; };
[[clang::returns_from(p.value.a)]] int *nested(Nested &p) { return &p.value.a; }
int nested_same(Nested &p) { return nested(p) - &p.value.a; }

struct [[clang::owns(items, int)]] Row { int n; };
struct [[clang::owns(rows, Row)]] Table {
  [[clang::lifetime_checked(trusted, returns_from(this.rows))]] Row& row(int);
};
int same_row(Table &t) {
  Row &r = t.row(0);
  return &r.n - &r.n;
}
int different_rows(Table &t) {
  return &t.row(0).n - &t.row(1).n; // common-error {{cannot prove positions belong to the same sequence}}
}

int copied(Pair &p, bool c) {
  auto i = pick(p, c);
  auto j = i;
  return i - j;
}
int independent(Pair &p) {
  auto i = pick(p, true);
  auto j = pick(p, false);
  return i - j; // common-error {{cannot prove positions belong to the same sequence}}
}

struct [[clang::owns(items, int)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *get();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};
struct Both {
  Buffer left, right;
  [[clang::returns_from(this.left.items)]] int *get() { return left.get(); }
  [[clang::destroys(this.right.items)]] void reset() { right.clear(); }
};
[[clang::lifetime_checked]] int *broad(Both &b) { return b.left.get(); }
[[clang::returns_from(b.left.any)]] int *part(Both &b) { return b.left.get(); }
int sibling() {
  Both b;
  auto p = b.get();
  auto q = part(b);
  b.reset();
  return *p + *q;
}
int broad_sibling() {
  Both b;
  auto p = broad(b);
  b.reset(); // common-note {{dependency invalidated here}}
  return *p; // common-error {{use of invalidated dependency}}
}
int child_kill() {
  Both b;
  auto p = broad(b);
  b.left.clear(); // common-note {{dependency invalidated here}}
  return *p; // common-error {{use of invalidated dependency}}
}
int child_kill_explicit() {
  Both b;
  auto p = part(b);
  b.left.clear(); // common-note {{dependency invalidated here}}
  return *p; // common-error {{use of invalidated dependency}}
}
[[clang::invalidates(p.a)]] // common-error {{invalid lifetime contract}}
void not_a_region(Pair &p) {}
[[clang::returns_from(p.any.a)]] // common-error {{invalid lifetime contract}}
int *invalid(Pair &p) { return &p.a; }
} // namespace app
