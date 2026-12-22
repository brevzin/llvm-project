// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(values, int, disjoint)]] Source {
  [[clang::lifetime_checked(trusted, destroys(this.values))]] void reset();
};
struct [[clang::lifetime_handle]] View {
  int *p;
  [[clang::lifetime_checked(trusted, from(s.values))]] View(Source &s);
  [[clang::lifetime_checked(trusted, from(origin(this)))]] int &get();
};
struct [[clang::owns(entries, View, disjoint)]] List {
  template <class T> using Move = T &&;
  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.entries, args...),
                            relocates(this.entries, Move), from(this.entries))]]
  View &append(Args &&...args);
  [[clang::lifetime_checked(trusted, from(this.entries))]] View &read();
  [[clang::lifetime_checked(trusted, clears(this.entries))]] void clear();
};

namespace [[clang::lifetime_checked]] app {
void source_dies() {
  Source s;
  List list;
  list.append(s);
  s.reset(); // expected-note {{borrow invalidated here}}
  ++list.read().get(); // expected-error {{use of invalidated borrow}}
}
void slot_dies() {
  Source s;
  List list;
  View &v = list.append(s);
  View copy = v;
  int &x = v.get();
  list.clear(); // expected-note {{borrow invalidated here}}
  ++x;
  ++copy.get();
  ++v.get(); // expected-error {{use of invalidated borrow}}
}
void uncertain_source(bool c) {
  Source a, b;
  List list;
  if (c)
    list.append(a);
  else
    list.append(b);
  a.reset(); // expected-note {{borrow invalidated here}}
  ++list.read().get(); // expected-error {{use of invalidated borrow}}
}
void reuse() {
  Source a, b;
  List list;
  list.append(a);
  list.clear();
  list.append(b);
  a.reset();
  ++list.read().get();
}
} // namespace app
