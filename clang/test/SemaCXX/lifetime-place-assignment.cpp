// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

// The constructor and assignment can affect completely different places.
struct [[clang::owns(a, int), clang::owns(b, int)]] Source {
  [[clang::lifetime_checked(trusted, returns_from(this.a))]] int &first();
  [[clang::lifetime_checked(trusted, returns_from(this.b))]] int &second();
  [[clang::lifetime_checked(trusted, destroys(this.a))]] void clear_first();
  [[clang::lifetime_checked(trusted, destroys(this.b))]] void clear_second();
};

struct Item {
  [[clang::destroys(s.a)]] Item(Source &s) { s.clear_first(); }
  [[clang::destroys(s.b)]] void operator=(Source &s) { s.clear_second(); }
};
struct Missing {
  [[clang::lifetime_checked]] Missing(Source &) {}
  void operator=(Source &);
};

template <class... Ts> struct [[clang::owns(parts, Ts...)]] Storage {
  template <unsigned I>
  [[clang::lifetime_checked(trusted,
      one_of((assigns(this.parts[I], s)),
             (destroys(others(this.parts[I])), constructs(this.parts[I], s))),
      returns_from(this))]]
  Storage &set(Source &s);
};
using S = Storage<int, Item, int>;
[[clang::lifetime_checked(trusted, returns_from(s.parts[0]))]] int &first(S &s);
[[clang::lifetime_checked(trusted, returns_from(s.parts[1]))]] Item &middle(S &s);
[[clang::lifetime_checked(trusted, returns_from(s.parts[2]))]] int &last(S &s);
[[clang::lifetime_checked(trusted)]] void observe(Item &);

struct Cell;
struct [[clang::owns(items, int)]] Reentrant {
  [[clang::lifetime_checked(trusted, invalidates(c.value))]] void operator=(Cell &c);
};
struct [[clang::owns(value, Reentrant)]] Cell {
  [[clang::lifetime_checked(trusted, assigns(this.value, c))]] void set(Cell &c);
};

namespace [[clang::lifetime_checked]] app {
void reentrant() {
  Cell c;
  c.set(c); // expected-error {{assignment may invalidate its destination storage}}
}

void construction_effect() {
  S s;
  Source src;
  int &x = src.first();
  s.set<1>(src); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void assignment_effect() {
  S s;
  Source src;
  int &x = src.second();
  s.set<1>(src); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void identity() {
  S s;
  Source src;
  Item &x = middle(s);
  s.set<1>(src);
  observe(x);
}
void replace_first() {
  S s;
  Source src;
  int &x = first(s);
  s.set<1>(src); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void replace_last() {
  S s;
  Source src;
  int &x = last(s);
  s.set<1>(src); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void unchecked() {
  Storage<Missing> s;
  Source src;
  s.set<0>(src); // expected-error {{call to 'operator=' has no verified lifetime contract}}
}
} // namespace app
