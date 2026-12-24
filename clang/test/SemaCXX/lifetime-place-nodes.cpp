// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

// Nodes stay in place when their order changes. Nothing here is a map: the
// checker sees two regions, and the fields of whatever is in each node.
template <class T> struct Entry {
  const int key;
  T value;
};

template <class E> struct [[clang::depends_on(nodes, order), clang::sequence(order)]] Position {
  [[clang::lifetime_checked(trusted, returns_from(this.nodes))]] E &operator*() const;
  [[clang::lifetime_checked(trusted, returns_from(this.nodes))]] E *operator->() const;
  [[clang::lifetime_checked(trusted, returns_from(this))]] Position &operator++();
};

template <class T> struct [[clang::owns(nodes, Entry<T>, disjoint), clang::owns(order, void *, disjoint)]] Chain {
  [[clang::lifetime_checked(trusted, returns_from(nodes = this.nodes, order = this.order))]]
  Position<Entry<T>> find(const int &key);
  [[clang::lifetime_checked(trusted, returns_from(this.nodes.value))]] T &at(const int &key);
  [[clang::lifetime_checked(trusted, invalidates(this.order))]] void reorder();
  [[clang::lifetime_checked(trusted, destroys(this.nodes, this.order))]] void clear();
};
using Ints = Chain<int>;

// operator-> can't smuggle out a pointer that the checker does not model.
struct Opaque { int *p; };
template <class T> struct [[clang::owns(items, T)]] Box {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] T *operator->();
};

namespace [[clang::lifetime_checked]] app {
int &arrow(Position<Entry<int>> i) { return i->value; } // inspect-remark {{returns_from(i.nodes.value)}}
int &star(Position<Entry<int>> i) { return (*i).value; } // inspect-remark {{returns_from(i.nodes.value)}}
Position<Entry<int>> lookup(Ints &c, int k) { return c.find(k); } // inspect-remark {{returns_from(nodes = c.nodes, order = c.order)}}
void shuffle(Ints &c) { c.reorder(); } // inspect-remark {{'shuffle': invalidates(c.order)}}

void reference_survives() {
  Ints c;
  auto i = c.find(1);
  int &x = i->value;
  int &y = arrow(i);
  shuffle(c);
  ++x;
  ++y;
  i = lookup(c, 1);
  ++i->value;
}

void arrow_uses_order() {
  Ints c;
  auto i = c.find(1);
  c.reorder(); // expected-note {{dependency invalidated here}}
  ++i->value; // expected-error {{use of invalidated dependency 'order'}}
}

void star_uses_order() {
  Ints c;
  auto i = c.find(1);
  c.reorder(); // expected-note {{dependency invalidated here}}
  ++(*i).value; // expected-error {{use of invalidated dependency 'order'}}
}

void arrow_result_depends_on_node() {
  Ints c;
  int &x = c.find(1)->value;
  c.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void unrelated_key() {
  Ints c;
  auto i = c.find(1);
  {
    int key = 2;
    i = c.find(key);
  }
  ++i->value;
}

void not_a_variable() {
  Ints c;
  auto *p = c.find(1).operator->(); // expected-error {{unsupported storage}}
}

void unmodeled_element(Box<Opaque> &b) {
  (void)b->p; // expected-error {{unsupported MemberExpr}}
}
} // namespace app
