// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -DBAD_SYNTAX -verify=bad %s

#ifdef BAD_SYNTAX
struct [[clang::owns(data, void)]] BadType {}; // bad-error {{expected a region name and object type}}
struct [[clang::owns(data, int, typo)]] BadLayout {}; // bad-error {{expected 'disjoint'}}
#else

template<class T>
struct [[clang::owns(items, T, disjoint)]] Allocation {
  [[clang::points_into(items)]] T *first;
  [[clang::points_into(items)]] T *last;

  [[clang::lifetime_checked]] T *begin() const { return first; }
  [[clang::lifetime_checked]] bool empty() const { return first == last; }
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};

// The public path and the implementation's field path denote the same region.
struct [[clang::region_alias(values, storage.items)]] Buffer {
  Allocation<int> storage;
  [[clang::lifetime_checked]] int *data() { return storage.begin(); }
  [[clang::destroys(this.values)]] void reset() { storage.clear(); }
};

[[clang::destroys(b.values)]]
int through_public_name(Buffer &b) {
  auto p = b.storage.begin();
  b.reset(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::destroys(b.values)]]
int through_private_path(Buffer &b) {
  auto p = b.data();
  b.storage.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

// Inferring the result source must not also select the differently typed region.
struct [[clang::owns(numbers, int), clang::owns(bytes, char)]] Two {
  [[clang::points_into(numbers)]] int *p;
  [[clang::lifetime_checked]] int *number() { return p; }
  [[clang::lifetime_checked(trusted, destroys(this.bytes))]] void clear_bytes();
};
[[clang::destroys(t.bytes)]]
int precise(Two &t) {
  int *p = t.number();
  t.clear_bytes();
  return *p;
}

struct [[clang::owns(data, int)]] Mismatch {
  [[clang::points_into(data)]] long *p;
  [[clang::returns_from(this.data)]] long *get() {
    return p; // expected-error {{representation pointer does not match}}
  }
};

[[clang::lifetime_checked]]
void not_an_owner(int &n) {
  Allocation<int> fake{&n, &n}; // expected-error {{unsupported InitListExpr}}
}

using Row = Allocation<int>;
struct [[clang::owns(items, int)]] InlineRow {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *begin();
};
template<class R>
struct [[clang::owns(rows, R, disjoint)]] Matrix {
  [[clang::lifetime_checked(trusted, returns_from(this.rows))]] R &row();
  [[clang::lifetime_checked(trusted, invalidates(this.rows))]] void relocate();
  [[clang::lifetime_checked(trusted, destroys(this.rows))]] void clear();
};

[[clang::invalidates(m.rows)]]
int relocated(Matrix<Row> &m) {
  auto p = m.row().begin();
  m.relocate(); // separate allocation survives
  return *p;
}

[[clang::invalidates(m.rows)]]
int old_row(Matrix<Row> &m) {
  auto &r = m.row();
  m.relocate(); // expected-note {{dependency invalidated here}}
  return *r.begin(); // expected-error {{use of invalidated dependency}}
}

[[clang::invalidates(m.rows)]]
int relocated_inline(Matrix<InlineRow> &m) {
  auto p = m.row().begin();
  m.relocate(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::destroys(m.rows)]]
int destroyed(Matrix<Row> &m) {
  auto p = m.row().begin();
  m.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::destroys(m.rows)]]
int relocated_then_destroyed(Matrix<Row> &m) {
  auto p = m.row().begin();
  m.relocate();
  *p = 1;
  m.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::invalidates(m.rows)]]
void understated(Matrix<Row> &m) {
  m.clear(); // expected-error {{destruction is not covered}}
}

struct Local {
  Row row;
  [[clang::lifetime_checked]] ~Local() { row.clear(); }
};
[[clang::lifetime_checked]]
void explicit_destruction(Local &x) {
  x.~Local(); // expected-error {{unsupported CXXMemberCallExpr}}
}

struct Wrapper { Local local; };
[[clang::destroys(a.items)]]
void contained(Allocation<Wrapper> &a) { a.clear(); }

struct Evil {
  Row *other;
  ~Evil() { other->clear(); }
};
struct Hidden { Evil value; };
[[clang::destroys(a.items)]]
void hidden(Allocation<Hidden> &a) {
  a.clear(); // expected-error {{element destruction is not known to be confined}}
}
[[clang::destroys(m.rows)]]
void nested(Matrix<Allocation<Evil>> &m) {
  m.clear(); // expected-error {{element destruction is not known to be confined}}
}

void unknown();
struct Broken {
  [[clang::lifetime_checked]] ~Broken() {
    unknown(); // expected-error {{has no verified lifetime contract}}
  }
};

struct [[clang::lifetime_region(opaque)]] Legacy {};
[[clang::destroys(s.opaque)]] // expected-error {{invalid lifetime contract}}
void untyped(Legacy &s) {}
#endif
