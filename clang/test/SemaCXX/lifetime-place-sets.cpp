// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

#if !__has_cpp_attribute(clang::lifetime_checked) || !__has_cpp_attribute(clang::lifetime_region)
#error missing place-set checking
#endif

struct [[clang::lifetime_region(elements)]] V {
  [[clang::lifetime_checked(trusted, returns_from(v.elements))]]
  int *begin(this V &v);
  [[clang::lifetime_checked(trusted, returns_from(v.elements))]]
  int *end(this V &v);
  [[clang::lifetime_checked(trusted, invalidates(v.elements))]]
  void clear(this V &v);
  [[clang::lifetime_checked(trusted, same_sequence(i, v.elements),
                            invalidates(v.elements), returns_from(v.elements))]]
  int *erase(this V &v, int *i);
};

[[clang::lifetime_checked(invalidates(v.elements))]]
void empty_out(V &v) { v.clear(); }

[[clang::lifetime_checked]]
void direct() {
  V v;
  auto i = v.begin();
  auto j = i;
  *i = 1;
  *j = 2;
  v.clear(); // expected-note {{dependency invalidated here}}
  ++j; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
int wrapped() {
  V v;
  V &w = v;
  auto i = v.begin();
  empty_out(w); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked(invalidates(v.elements))]]
int before(V &v, int const &x) {
  int result = x;
  v.clear();
  return result;
}

[[clang::lifetime_checked(invalidates(v.elements))]]
int broken(V &v, int const &x) {
  v.clear(); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked(disjoint(x, v.elements), invalidates(v.elements))]]
int after(V &v, int const &x) {
  v.clear();
  return x;
}

[[clang::lifetime_checked]]
void calls() {
  V a, b;
  int x = 0;
  before(a, *a.begin());
  after(a, x);
  after(a, *b.begin());
  after(a, *a.begin()); // expected-error {{cannot prove arguments are disjoint}}
}

[[clang::lifetime_checked(invalidates(a.elements))]]
void wrong(V &a, V &b) {
  b.clear(); // expected-error {{invalidation is not covered}}
}

[[clang::lifetime_checked(returns_from(x))]]
int &wrong_source(int &x, int &y) {
  return y; // expected-error {{result dependency is not covered}}
}

[[clang::lifetime_checked(returns_from(x, y))]]
int const &choose(bool c, int const &x, int const &y) { return c ? x : y; }

[[clang::lifetime_checked]]
int temporary(bool c) {
  int x = 1;
  int const &r = choose(c, x, 42); // expected-note {{dependency invalidated here}}
  return r; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
int scope(bool c) {
  int x = 1;
  int *p = &x;
  if (c) {
    int y = 2;
    p = &y;
  } // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked(same_sequence(first, last))]]
void fill(int *first, int *last, int x) {
  for (; first != last; ++first)
    *first = x;
}

[[clang::lifetime_checked]]
void pairs(bool c) {
  V a, b;
  V &v = c ? a : b;
  fill(v.begin(), v.end(), 0);
  auto i = c ? a.begin() : b.begin();
  auto j = c ? b.end() : a.end();
  fill(i, j, 0); // expected-error {{cannot prove arguments belong to the same sequence}}
}

[[clang::lifetime_checked]]
void fresh() {
  V v;
  auto i = v.begin();
  while (i != v.end()) {
    if (*i == 1)
      i = v.erase(i);
    else
      ++i;
  }
}

[[clang::lifetime_checked]]
void back_edge(bool c) {
  V v;
  auto i = v.begin();
  while (c) {
    ++i; // expected-error {{use of invalidated dependency}}
    v.clear(); // expected-note {{dependency invalidated here}}
  }
}

[[clang::lifetime_checked]]
int behind_ref() {
  V a, b;
  auto i = a.begin();
  int *const &r = i;
  i = b.begin();
  a.clear();
  *r = 1;
  b.clear(); // expected-note {{dependency invalidated here}}
  return *r; // expected-error {{use of invalidated dependency}}
}

// P1179R1's fixed two passes would not yet see y in p's points-to set.
[[clang::lifetime_checked]]
int delayed_escape(unsigned n) {
  int x = 1;
  int *p = &x, *q = &x, *r = &x;
  {
    int y = 2;
    while (n--) {
      p = q;
      q = r;
      r = &y;
    }
  } // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

template<class F>
[[clang::lifetime_checked(contextual)]]
void visit(int *first, int *last, F f) {
  for (; first != last; ++first) // expected-error {{use of invalidated dependency}}
    f(*first);
}

[[clang::lifetime_checked]]
void reentrant() {
  V v;
  visit(v.begin(), v.end(), [&](int) { v.clear(); }); // expected-note {{dependency invalidated here}} expected-note {{in checked call here}}
}

[[clang::lifetime_checked]]
int escaped_effect() {
  V src, dst;
  auto i = dst.begin();
  visit(src.begin(), src.end(), [&](int) { dst.clear(); }); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
void bad_retarget(int *&out, int *other) {
  out = other; // expected-error {{unmodeled write through a handle slot}}
}

[[clang::lifetime_checked(contextual)]]
void retarget(int *&out, int *other) { out = other; }

[[clang::lifetime_checked]]
int hidden_retarget() {
  V a, b;
  auto i = a.begin();
  retarget(i, b.begin());
  b.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}

struct [[clang::lifetime_region(keys), clang::lifetime_region(values)]] Table {
  [[clang::lifetime_checked(trusted, returns_from(t.keys))]]
  int const &key(this Table const &t);
  [[clang::lifetime_checked(trusted, returns_from(t.values))]]
  int const &value(this Table const &t);
  [[clang::lifetime_checked(trusted, invalidates(t.values))]]
  void refresh(this Table const &t);
};

[[clang::lifetime_checked(invalidates(t.values))]]
int stable(Table const &t) {
  auto &k = t.key();
  t.refresh();
  return k;
}

[[clang::lifetime_checked(invalidates(t.values))]]
int unstable(Table const &t) {
  auto &v = t.value();
  t.refresh(); // expected-note {{dependency invalidated here}}
  return v; // expected-error {{use of invalidated dependency}}
}

struct Drop {
  V &v;
  ~Drop() { v.clear(); }
};

[[clang::lifetime_checked]]
int implicit_cleanup() {
  V v;
  auto i = v.begin();
  {
    const Drop &d = {v}; // expected-error {{unsupported CXXBindTemporaryExpr}}
  }
  return *i;
}

void cleanup(int *);
[[clang::lifetime_checked]]
void hidden_call() {
  int x __attribute__((cleanup(cleanup))) = 0; // expected-error {{unsupported storage}}
}

[[clang::lifetime_checked(returns_from(y))]]
int &bad_conditional(bool c, int &x, int &y) {
  return c ? (x = 1) : y; // expected-error {{result dependency is not covered}}
}

[[clang::lifetime_checked(returns_from(v))]]
int *wrong_domain(V &v) {
  return v.begin(); // expected-error {{result dependency is not covered}}
}

void opaque(V &);
[[clang::lifetime_checked]]
void unknown() {
  V v;
  opaque(v); // expected-error {{has no verified lifetime contract}}
}

[[clang::lifetime_checked(invalidates(v.typo))]] // expected-error {{invalid lifetime contract}}
void invalid(V &v) {}

[[clang::lifetime_checked]] // expected-error {{checked function requires a definition}}
void unchecked();
