// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

// Same element, same insertion, different relocation policies.
template <class T, template <class> class Policy>
struct [[clang::owns(entries, T, disjoint)]] Table {
  template <class U> using source = Policy<U>;

  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.entries, args...),
                            relocates(this.entries, source), returns_from(this.entries))]]
  T &append(Args &&...args);
};

template <class T> using Copy = const T &;
template <class T> using Move = T &&;
template <class T> using Wrong = int &;

struct Item {
  int n;
  [[clang::lifetime_checked]] Item(int x) : n(x) {}
  [[clang::lifetime_checked]] Item(const Item &x) : n(x.n) {}
  Item(Item &&);
  [[clang::lifetime_checked]] ~Item() {}
};

struct Drop {
  [[clang::lifetime_checked]] Drop(int) {}
  ~Drop();
};

struct Target;
using Items = Table<Target, Move>;
struct Target {
  [[clang::lifetime_checked(trusted, invalidates(t.entries))]] Target(Items &t);
};

namespace [[clang::lifetime_checked]] app {
void copy() {
  Table<Item, Copy> t;
  auto &old = t.append(42);
  auto &fresh = t.append(old); // expected-note {{dependency invalidated here}}
  ++fresh.n;
  ++old.n; // expected-error {{use of invalidated dependency}}
}

void unchecked_move() {
  Table<Item, Move> t;
  t.append(42); // expected-error {{call to 'Item' has no verified lifetime contract}}
                // expected-note@-1 {{while checking relocation from 'Item &&'}}
}

void wrong_source() {
  Table<Item, Wrong> t;
  t.append(42); // expected-error {{expected a relocation source reference to the element type}}
}

[[clang::invalidates(t.entries)]]
void unknown_cleanup(Table<Drop, Copy> &t) {
  t.append(42); // expected-error {{element destruction is not known to be confined}}
}

void reentry() {
  Items t;
  t.append(t); // expected-error {{constructor may invalidate its destination storage}}
}

[[clang::invalidates(t.entries)]]
Item &implicit_origin(Table<Item, Copy> &t) { return t.append(42); }
} // namespace app
