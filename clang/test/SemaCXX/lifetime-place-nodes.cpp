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
  // Constructs part of an element. The key is a scalar, so reading it is harmless.
  [[clang::lifetime_checked(trusted, invalidates(this.order), constructs(this.nodes.value),
                            returns_from(this.nodes.value))]]
  T &operator[](const int &key);
  [[clang::lifetime_checked(trusted, invalidates(this.order))]] void reorder();
  [[clang::lifetime_checked(trusted, destroys(this.nodes, this.order))]] void clear();
};
using Ints = Chain<int>;

struct [[clang::owns(elements, int, disjoint)]] Row {
  [[clang::lifetime_checked(trusted)]] Row();
  [[clang::lifetime_checked(trusted)]] ~Row();
  [[clang::lifetime_checked(trusted, returns_from(this.elements))]] int &front();
  [[clang::lifetime_checked(trusted, invalidates(this.elements))]] void push(int n);
  [[clang::lifetime_checked(trusted, destroys(this.elements))]] int clear();
};
using Rows = Chain<Row>;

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

// An element owns its own storage, which is not affected by the order.
void add(Rows &c, int key, int n) { c[key].push(n); } // inspect-remark {{'add': invalidates(c.order), invalidates(c.nodes.value.elements)}}
Entry<Row> &entry(Position<Entry<Row>> i) { return *i; } // inspect-remark {{returns_from(i.nodes)}}
Row &row(Position<Entry<Row>> i) { return i->value; } // inspect-remark {{returns_from(i.nodes.value)}}

void only_order() {
  Rows c;
  c[1].push(42);
  auto i = c.find(1);
  Row &v = row(i);
  int &x = v.front();
  c.reorder(); // expected-note {{dependency invalidated here}}
  ++x;
  v.push(1);
  i->value.clear(); // expected-error {{use of invalidated dependency 'order'}}
}

void only_interior() {
  Rows c;
  auto i = c.find(1);
  Row &v = entry(i).value;
  int &x = v.front();
  v.clear(); // expected-note {{dependency invalidated here}}
  i->value.push(1);
  v.push(2);
  ++x; // expected-error {{use of invalidated dependency}}
}

void insertion_can_reorder() {
  Rows c;
  auto i = c.find(1);
  int &x = c.at(1).front();
  Row &v = c[2]; // expected-note {{dependency invalidated here}}
  ++x;
  v.push(1);
  i->value.push(1); // expected-error {{use of invalidated dependency 'order'}}
}

// The object expression is finished before any other argument, and a sole
// argument has no siblings. Otherwise the order could matter.
void observe(Row &r, int n) {}
void observe(Row &r) {}
void sequenced(Rows &c, Row &r) {
  c[1].push(r.front());
  observe(c[1]);
  observe(c[1], c[2].clear()); // expected-error {{unsupported CallExpr}}
}
void later_argument(Rows &c) {
  c[1].front() = 0;
  c[1].push(c[2].clear()); // expected-error {{unsupported CXXMemberCallExpr}}
}

void unmodeled_element(Box<Opaque> &b) {
  (void)b->p; // expected-error {{unsupported MemberExpr}}
}
} // namespace app
