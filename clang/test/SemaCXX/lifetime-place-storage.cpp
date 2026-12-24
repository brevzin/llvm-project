// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::lifetime_region(items)]] Row {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *start();
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *finish();
  [[clang::lifetime_checked(trusted, invalidates(this.items))]] void clear();
};

struct [[clang::lifetime_region(rows)]] Matrix {
  [[clang::lifetime_checked(trusted, returns_from(this.rows))]] Row &row(int);
  [[clang::lifetime_checked(trusted, invalidates(this.rows))]] void reset();
};

namespace [[clang::lifetime_checked]] app {
struct Views { int *left; int *right; };
struct Refs { int &left; int &right; };

int sibling() {
  Row a, b;
  Views v{a.start(), b.start()};
  a.clear();
  return *v.right;
}

int copied() {
  Row a, b;
  Views v{a.start(), b.start()};
  auto copy = v;
  v.left = b.start();
  a.clear(); // expected-note {{dependency invalidated here}}
  *v.left = 42;
  return *copy.left; // expected-error {{use of invalidated dependency}}
}

int reference_field() {
  Row a, b;
  Refs refs{*a.start(), *b.start()};
  b.clear(); // expected-note {{dependency invalidated here}}
  refs.left = 1;
  return refs.right; // expected-error {{use of invalidated dependency}}
}

int branch(bool c) {
  Row a, b;
  Views v{a.start(), a.start()};
  int *&alias = v.right;
  if (c) alias = b.start();
  b.clear(); // expected-note {{dependency invalidated here}}
  return *v.right; // expected-error {{use of invalidated dependency}}
}

int scope() {
  int x = 0;
  Views v{&x, &x};
  {
    int y = 1;
    v.left = &y;
  } // expected-note {{dependency invalidated here}}
  return *v.left; // expected-error {{use of invalidated dependency}}
}

int implicit_then(bool c) {
  int x = 0, *p = &x;
  if (c) int y = 1, *q = (p = &y); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

int implicit_else(bool c) {
  int x = 0, *p = &x;
  if (c) return x;
  else int y = 1, *q = (p = &y); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

int implicit_while(unsigned n) {
  int x = 0, *p = &x;
  while (n--) int y = 1, *q = (p = &y); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

void implicit_for(unsigned n) {
  int x = 0, *p = &x;
  for (; n--; ++*p) // expected-error {{use of invalidated dependency}}
    int y = 1, *q = (p = &y); // expected-note {{dependency invalidated here}}
}

int outer_kill() {
  Matrix m;
  auto &r = m.row(0);
  auto i = r.start();
  m.reset(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}

int inner_kill() {
  Matrix m;
  auto &r = m.row(0);
  auto i = r.start();
  r.clear(); // expected-note {{dependency invalidated here}}
  r.start(); // the owner still exists
  return *i; // expected-error {{use of invalidated dependency}}
}

bool selected() {
  Matrix m;
  auto &r = m.row(0);
  return r.start() == r.finish();
}

bool unrelated() {
  Matrix m;
  auto &r = m.row(0);
  auto &s = m.row(1);
  return r.start() == s.finish(); // expected-error {{cannot prove positions belong to the same sequence}}
}

void store(Views& dst, int* x) {
  dst.left = x; // expected-error {{unmodeled write through a handle slot}}
}
} // namespace app
