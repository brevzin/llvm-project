// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(items, int, disjoint)]] Box {
  [[clang::lifetime_checked(trusted)]] Box();
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &item();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void reset();
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] void take(Box &src);
  [[clang::lifetime_checked(trusted, exchanges(src.items, this.items))]] void swap(Box &src);

  // A policy can either transfer storage or copy into fresh storage while
  // leaving the source alone. No caller knows which representation was used.
  [[clang::lifetime_checked(trusted,
      one_of((transfers(src.items, this.items)), (destroys(this.items))))]]
  void take_or_copy(Box &src);

  // If even one path destroys the source, its old loans cannot be used.
  [[clang::lifetime_checked(trusted,
      one_of((transfers(src.items, this.items)), (destroys(this.items, src.items))))]]
  void take_or_rebuild(Box &src);
};

namespace [[clang::lifetime_checked]] app {
void maybe(Box &a, Box &b, bool c) { // inspect-remark {{destroys(b.items), disjoint(a, b), storage(a.items -> a.items | b.items)}}
  if (!c) return;
  b.take(a);
}
void relay(Box &a, Box &b, bool c) { // inspect-remark {{storage(a.items -> a.items | b.items)}}
  maybe(a, b, c);
}
void transfer_then_reuse(Box &a, Box &b) { // inspect-remark {{storage(a.items -> b.items)}}
  b.take(a);
  a.reset();
}
void round_trip(Box &a, Box &b) {
  Box temp;
  temp.take(a);
  a.take(b);
  b.take(temp);
}
void branch(bool c) {
  Box a, b;
  int &x = a.item();
  relay(a, b, c);
  ++x;
  a.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void same_owner(bool c) {
  Box a;
  maybe(a, a, c); // expected-error {{cannot prove arguments are disjoint}}
}
void reusing_source() {
  Box a, b;
  int &x = a.item();
  transfer_then_reuse(a, b);
  a.reset();
  ++x;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void simultaneous() {
  Box a, b;
  int &x = a.item(), &y = b.item();
  round_trip(a, b);
  b.reset(); // expected-note {{dependency invalidated here}}
  ++y;
  ++x; // expected-error {{use of invalidated dependency}}
}
void policy() {
  Box a, b;
  int &x = a.item();
  b.take_or_copy(a);
  ++x;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void destructive_policy() {
  Box a, b;
  int &x = a.item();
  b.take_or_rebuild(a); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void loop(Box &a, Box &b, int n) { // inspect-remark {{storage(a.items -> a.items | b.items)}}
  while (n--)
    a.swap(b);
}
void repeated_swaps(int n) {
  Box a, b;
  int &x = a.item();
  loop(a, b, n);
  ++x;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void discard(Box &a) {
  Box tmp;
  tmp.take(a);
}
void local_destination() {
  Box a;
  int &x = a.item();
  discard(a); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace app
