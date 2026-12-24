// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(items, int, disjoint)]] Box {
  [[clang::lifetime_checked(trusted, empty(this.items))]] Box();
  [[clang::lifetime_checked(trusted)]] Box(int);
  Box(double);
  [[clang::lifetime_checked(trusted, copies(this.items, src.items))]] Box(const Box &src);
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] Box(Box &&src);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &item();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void reset();
};

template<class T>
[[clang::lifetime_checked(trusted, returns_from(t))]] T&& move(T& t);

namespace [[clang::lifetime_checked]] app {
Box copy(const Box &v, bool b) { // inspect-remark {{inferred lifetime contract for 'copy': none}}
  if (b)
    return v;
  return {};
}
Box value(Box v, bool b) { // inspect-remark {{storage(v.items -> result.items | destroyed)}}
  if (b)
    return v;
  return {};
}
void consume(Box v) {} // inspect-remark {{destroys(v.items)}}
int& dangling(Box v) {
  return v.item(); // expected-error {{result dependency is not covered}}
}
void pass_by_value(bool b) {
  Box a(1);
  int &x = a.item();
  auto other = value(a, b);
  other.reset();
  consume(a);
  ++x;
  consume(move(a)); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void conditional(bool b) {
  Box a(1);
  int &x = a.item();
  auto r = value(move(a), b); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
Box identity(Box v) { return v; } // inspect-remark {{storage(v.items -> result.items)}}
Box take(Box &v) { return move(v); } // inspect-remark {{storage(v.items -> result.items)}}
Box relay(Box &v) { return identity(move(v)); } // inspect-remark {{storage(v.items -> result.items)}}
Box maybe(Box &v, bool b) { // inspect-remark {{storage(v.items -> result.items | v.items)}}
  if (b) return move(v);
  return {};
}
void follows_result() {
  Box v(1);
  int &x = v.item();
  auto r = relay(v);
  v.reset();
  ++x;
  r.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void either_owner(bool b) {
  Box v(1);
  int &x = v.item();
  auto r = maybe(v, b);
  ++x;
  v.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void discarded() {
  Box v(1);
  int &x = v.item();
  (void)take(v), ++x; // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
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
  b.reset(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace app
