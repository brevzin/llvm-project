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

namespace [[clang::lifetime_checked]] test {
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
