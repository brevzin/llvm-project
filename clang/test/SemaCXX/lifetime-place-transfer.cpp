// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(items, int, disjoint)]] Box {
  [[clang::lifetime_checked(trusted)]] Box();
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] Box(Box &&src);
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] void take(Box &src);
  [[clang::lifetime_checked(trusted, exchanges(other.items, this.items))]] void swap(Box &other);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &item();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void reset();
};
[[clang::lifetime_checked(trusted, returns_from(b))]] Box &&move(Box &b);

struct [[clang::owns(items, int)]] Inline {
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] void take(Inline &src);
};

namespace [[clang::lifetime_checked]] app {
void move_construct() {
  Box a;
  int &x = a.item();
  Box &owner = a;
  Box b(move(a));
  owner.reset();
  ++x;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void scope() {
  Box a;
  int &x = a.item();
  {
    Box b(move(a));
    ++x;
  } // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
int longer_lived_target() {
  Box b;
  int n = 0;
  int *p = &n;
  {
    Box a;
    p = &a.item();
    b.take(a);
  }
  return *p;
}
void replace() {
  Box a, b;
  auto &old = b.item();
  auto &x = a.item();
  b.take(a); // expected-note {{dependency invalidated here}}
  a.reset();
  ++x;
  ++old; // expected-error {{use of invalidated dependency}}
}
void simultaneous() {
  Box a, b;
  int &x = a.item(), &y = b.item();
  a.swap(b);
  a.reset(); // expected-note {{dependency invalidated here}}
  ++x;
  ++y; // expected-error {{use of invalidated dependency}}
}
void no_revival() {
  Box a, b;
  int &x = a.item();
  a.reset(); // expected-note {{dependency invalidated here}}
  b.take(a);
  ++x; // expected-error {{use of invalidated dependency}}
}
void inline_storage() {
  Inline a, b;
  b.take(a); // expected-error {{has no verified lifetime contract}}
}
} // namespace app
