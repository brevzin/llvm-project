// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(items, int, disjoint)]] Box {
  [[clang::lifetime_checked(trusted, empty(this.items))]] Box();
  [[clang::lifetime_checked(trusted)]] Box(int);
  Box(double);
  [[clang::lifetime_checked(trusted, copies(src.items))]] Box(const Box &src);
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] Box(Box &&src);
  [[clang::lifetime_checked(trusted, from(this.items))]] int &item();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void reset();
};

namespace [[clang::lifetime_checked]] app {
Box copy(const Box &v, bool b) { // inspect-remark {{inferred lifetime contract for 'copy': none}}
  if (b)
    return v;
  return {};
}
Box construct() { return {42}; }
Box unverified() {
  return {1.5}; // expected-error {{has no verified lifetime contract}}
}
void independent() {
  Box a(1);
  auto b = copy(a, true);
  int &x = b.item();
  a.reset();
  ++x;
  b.reset(); // expected-note {{borrow invalidated here}}
  ++x; // expected-error {{use of invalidated borrow}}
}
} // namespace app
