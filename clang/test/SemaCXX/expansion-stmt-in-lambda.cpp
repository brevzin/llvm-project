// RUN: %clang_cc1 -std=c++26 -freflection -fsyntax-only -verify %s
// Copyright 2026 Jump Trading LLC

// Expansion statements whose range is dependent, in the body of a lambda, and
// expansion statements whose body declares a copy-elision candidate.

struct S { int a; int b; int c; };

// A lambda in a function template: finishing the full-expressions of the
// expansion statement in the lambda must not lose track of the call operator
// (this used to assert).
template <class T> constexpr int in_lambda(const T &t) {
  auto l = [&] {
    int total = 0;
    template for (const auto &e : t)
      total += e;
    template for (int i = 0; const auto &e : t)
      total += e * ++i;
    return total;
  };
  return l();
}
static_assert(in_lambda(S{1, 2, 3}) == 6 + 14);

// A generic lambda with no captures: the expansion statement's own '__range'
// variable is local to the call operator and must not be captured.
constexpr auto generic = [](const auto &t) {
  int total = 0;
  template for (const auto &e : t)
    total += e;
  return total;
};
static_assert(generic(S{1, 2, 3}) == 6);

template <class T> constexpr int generic_in_template(const T &t) {
  return [](const auto &u) {
    int total = 0;
    template for (const auto &e : u)
      total += e;
    return total;
  }(t);
}
static_assert(generic_in_template(S{1, 2, 3}) == 6);

// But a variable from the enclosing function still has to be captured.
int needs_capture() {
  int z = 0; // expected-note 1+ {{'z' declared here}}
  auto l = [](const auto &t) { // expected-note 1+ {{lambda expression begins here}} \
                               // expected-note 1+ {{capture 'z' by}} \
                               // expected-note 1+ {{default capture by}}
    template for (const auto &e : t)
      z += e; // expected-error 1+ {{variable 'z' cannot be implicitly captured in a lambda with no capture-default specified}} \
              // expected-note 0+ {{in instantiation of expansion statement}}
  };
  l(S{1, 2, 3}); // expected-note 0+ {{in instantiation of}}
  return z;
}

// A named-return candidate declared in the body of an expansion statement in
// a function template (this used to hit llvm_unreachable).
struct R {
  int v;
  constexpr R(int v) : v(v) {}
  constexpr R(const R &o) : v(o.v) {}
};

template <class T> constexpr R find(const T &t, int which) {
  int i = 0;
  template for (const auto &e : t) {
    R r(e);
    if (i++ == which)
      return r;
  }
  return R(-1);
}
static_assert(find(S{10, 20, 30}, 1).v == 20);
static_assert(find(S{10, 20, 30}, 3).v == -1);

constexpr auto find_generic = [](const auto &t, int which) -> R {
  int i = 0;
  template for (const auto &e : t) {
    R r(e);
    if (i++ == which)
      return r;
  }
  return R(-1);
};
static_assert(find_generic(S{10, 20, 30}, 2).v == 30);
