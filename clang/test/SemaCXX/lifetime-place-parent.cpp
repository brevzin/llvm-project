// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s

struct [[clang::lifetime_handle]] Cursor {
  [[clang::lifetime_checked(trusted, from(this))]] Cursor& advance();
  [[clang::lifetime_checked(trusted, from(origin(this)))]] int& read();
};
struct [[clang::lifetime_handle]] Reader {
  [[clang::lifetime_checked(trusted, from(x))]] Reader(int& x);
  [[clang::lifetime_checked(trusted, anchored(this))]] Cursor start();
};

struct [[clang::owns(codes, int, disjoint)]] Packet {};
struct [[clang::lifetime_handle]] Query {
  [[clang::lifetime_checked(trusted, yields(this))]] int& get();
};
template<class F>
[[clang::lifetime_checked(trusted, maps(p.codes, f))]] Query lookup(Packet& p, F&& f);

namespace [[clang::lifetime_checked]] test {
void projection(Packet& p, int& external) {
  auto q = lookup(p, [&](int) -> int& { return external; });
  ++q.get();
}
void unknown(Query q) {
  ++q.get(); // expected-error {{operation requires a checked callable binding}}
}
void copy(int& x) {
  Reader a(x);
  auto i = a.start();
  {
    Reader b(x);
    auto j = b.start();
    i = j;
  } // expected-note {{borrow invalidated here}}
  i.advance(); // expected-error {{use of invalidated borrow}}
}
int& read(int& x) {
  return Reader(x).start().read();
}
Cursor escape(int& x) {
  Reader r(x);
  return r.start(); // expected-error {{cannot export a parent-dependent handle}}
}
} // namespace test
