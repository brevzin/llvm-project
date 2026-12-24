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

// The result of an insertion carries the dependencies of its only handle.
template <class E> struct Inserted {
  Position<E> where;
  bool fresh;
};

template <class T> struct [[clang::owns(nodes, Entry<T>, disjoint), clang::owns(order, void *, disjoint)]] Chain {
  [[clang::lifetime_checked(trusted, returns_from(nodes = this.nodes, order = this.order))]]
  Position<Entry<T>> find(const int &key);
  [[clang::lifetime_checked(trusted, returns_from(this.nodes.value))]] T &at(const int &key);
  // Constructs part of an element. The key is a scalar, so reading it is harmless.
  [[clang::lifetime_checked(trusted, one_of((), (invalidates(this.order), constructs(this.nodes.value))),
                            returns_from(this.nodes.value))]]
  T &operator[](const int &key);
  template <class... Args>
  [[clang::lifetime_checked(trusted, one_of((), (invalidates(this.order), constructs(this.nodes.value, args...))),
                            returns_from(nodes = this.nodes, order = this.order))]]
  Inserted<Entry<T>> emplace(const int &key, Args &&...args);
  template <class... Args>
  [[clang::lifetime_checked(trusted, invalidates(this.order), constructs(this.nodes.value, args...))]]
  void always(const int &key, Args &&...args);
  template <class U>
  [[clang::lifetime_checked(trusted, one_of((assigns(this.nodes.value, u)),
                                            (invalidates(this.order), constructs(this.nodes.value, u))),
                            returns_from(nodes = this.nodes, order = this.order))]]
  Inserted<Entry<T>> put(const int &key, U &&u);
  // Neither the handle nor the pack is accounted for.
  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.nodes.value, args...))]]
  void hinted(Position<Entry<T>> hint, Args &&...args);
  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.nodes.value))]]
  void forgetful(const int &key, Args &&...args);
  // At most one outcome does nothing, and one has to consume the pack.
  [[clang::lifetime_checked(trusted, one_of(()))]] void only_empty();
  [[clang::lifetime_checked(trusted, one_of((), ()))]] void two_empty();
  template <class... Args>
  [[clang::lifetime_checked(trusted, one_of((), (invalidates(this.order))))]]
  void unused_pack(const int &key, Args &&...args);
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

// The constructor and the assignment can have different effects.
struct Item {
  int n;
  [[clang::lifetime_checked]] explicit Item(int n) : n(n) {}
  [[clang::lifetime_checked(trusted, destroys(r.elements))]] explicit Item(Row &r);
  [[clang::lifetime_checked(trusted, invalidates(c.order))]] explicit Item(Chain<Item> &c);
  [[clang::lifetime_checked]] void operator=(Row &r) {}
};
static_assert(sizeof(Entry<Item>)); // Not otherwise instantiated.

// A constructor or an assignment can promise to remove borrows.
struct [[clang::lifetime_handle]] View {
  int *p;
  [[clang::lifetime_checked(trusted, returns_from(r.elements))]] View(Row &r);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int &get();
};
struct [[clang::owns(views, View, disjoint)]] Views {
  [[clang::lifetime_checked(trusted, empty(this.views))]] Views();
  template <class T> using Move = T &&;
  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.views, args...), relocates(this.views, Move),
                            returns_from(this.views))]]
  View &append(Args &&...args);
  [[clang::lifetime_checked(trusted, returns_from(this.views))]] View &front();
  [[clang::lifetime_checked(trusted, clears(this.views))]] void clear();
};
namespace [[clang::lifetime_checked]] app {
struct ClearsViews {
  explicit ClearsViews(Views &v) { v.clear(); }
  void operator=(Views &v) {}
};
struct AlwaysClearsViews {
  explicit AlwaysClearsViews(Views &v) { v.clear(); }
  void operator=(Views &v) { v.clear(); }
};
static_assert(sizeof(Entry<ClearsViews>) == sizeof(Entry<AlwaysClearsViews>));
}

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

// Neither the order nor the key says which element is constructed.
void emplace(Rows &c, int key) { c.emplace(key); } // inspect-remark {{'emplace': invalidates(c.order)}}
void emplace_keeps_elements() {
  Rows c;
  auto i = c.find(1);
  int &x = i->value.front();
  emplace(c, 2); // expected-note {{dependency invalidated here}}
  ++x;
  ++i; // expected-error {{use of invalidated dependency 'order'}}
}

void inserted_result() {
  Rows c;
  c.emplace(1).where->value.push(1);
  auto i = c.emplace(2).where;
  i->value.push(1);
  auto r = c.emplace(3);
  auto copy = r;
  if (r.fresh)
    copy.where->value.push(2);
  c.reorder(); // expected-note {{dependency invalidated here}}
  if (r.fresh)
    ++copy.where; // expected-error {{use of invalidated dependency 'order'}}
}
void inserted_reference() {
  Rows c;
  auto &&r = c.emplace(1);
  if (r.fresh)
    r.where->value.push(1); // expected-error {{unsupported MemberExpr}}
}

// The handle has its own dependency, but the object itself is a temporary.
struct Borrow { int *p; int n; };
[[clang::lifetime_checked(trusted, returns_from(x))]] Borrow borrow(int &x);
int &size(Borrow &&b) { return b.n; }
void product(int &x) {
  auto b = borrow(x);
  int &y = *borrow(x).p;
  ++*b.p;
  ++y;
  ++size(borrow(x));
  int &n = size(borrow(x)); // expected-note {{dependency invalidated here}}
  ++n; // expected-error {{use of invalidated dependency}}
}
int &local_product() {
  int x = 0;
  return *borrow(x).p; // expected-error {{result dependency is not covered}}
}
Inserted<Entry<Row>> inserted_across_calls(Rows &c) { return c.emplace(1); } // expected-error {{unsupported result type}}
void inserted_parameter(Inserted<Entry<Row>> &r) {
  r.where->value.clear(); // expected-error {{unsupported MemberExpr}}
}

void selected_constructor() {
  Chain<Item> c;
  Row r;
  int &x = r.front();
  c.emplace(1, x);
  ++x;
  c.emplace(1, r); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void construct_or_assign() {
  Chain<Item> c;
  Row r;
  int &x = r.front();
  Item &item = c.at(1);
  c.put(1, r); // expected-note {{dependency invalidated here}}
  ++item.n;
  ++x; // expected-error {{use of invalidated dependency}}
}
void reentrant() {
  Chain<Item> c;
  c.emplace(1, c); // expected-error {{constructor may invalidate the owner that called it}}
}
// An existing element means that the constructor doesn't run, so nothing that
// it promises to do can be relied on.
void maybe_clear(Chain<ClearsViews> &c, Views &v) { c.emplace(1, v); } // inspect-remark {{'maybe_clear': invalidates(c.order), destroys(v.views)}}
void always_clear(Chain<ClearsViews> &c, Views &v) { c.always(1, v); } // inspect-remark {{survives(c, destroys(v.views)), clears(v.views)}}
int &constructor_might_not_run() {
  Chain<ClearsViews> c;
  Row other;
  Views v;
  Row r;
  v.append(r);
  c.emplace(1, v);
  v.append(other);
  r.clear(); // expected-note {{dependency invalidated here}}
  return v.front().get(); // expected-error {{use of invalidated dependency}}
}
void wrapped() {
  Chain<ClearsViews> c;
  Row r, other;
  Views v;
  v.append(r);
  always_clear(c, v);
  v.append(other);
  r.clear();
  ++v.front().get();
  maybe_clear(c, v);
  v.append(r);
  other.clear(); // expected-note {{dependency invalidated here}}
  ++v.front().get(); // expected-error {{use of invalidated dependency}}
}
// Construction still might have happened.
void constructor_might_run() {
  Chain<ClearsViews> c;
  Row r;
  Views v;
  View &slot = v.append(r);
  c.emplace(1, v); // expected-note {{dependency invalidated here}}
  ++slot.get(); // expected-error {{use of invalidated dependency}}
}
// One of these always happens, but only the constructor clears.
void assignment_keeps() {
  Chain<ClearsViews> c;
  Row r, other;
  Views v;
  v.append(r);
  c.put(1, v);
  v.append(other);
  r.clear(); // expected-note {{dependency invalidated here}}
  ++v.front().get(); // expected-error {{use of invalidated dependency}}
}
// Both clear, whichever is selected.
void both_clear() {
  Chain<AlwaysClearsViews> c;
  Row r, other;
  Views v;
  v.append(r);
  c.put(1, v);
  v.append(other);
  r.clear();
  ++v.front().get();
}
void malformed_only_empty(Rows &c) {
  c.only_empty(); // expected-error {{call to 'only_empty' has no verified lifetime contract}}
}
void malformed_two_empty(Rows &c) {
  c.two_empty(); // expected-error {{call to 'two_empty' has no verified lifetime contract}}
}
void malformed_unused_pack(Rows &c) {
  c.unused_pack(1, 2); // expected-error {{call to 'unused_pack' has no verified lifetime contract}}
}

void missing_assignment(Chain<Item> &c, int n) {
  c.emplace(1, n);
  c.put(1, n); // expected-error {{unsupported delegated assignment or argument conversion}}
}
void unlisted_handle(Rows &c) {
  c.hinted(c.find(1)); // expected-error {{call to 'hinted' has no verified lifetime contract}}
}
void unlisted_pack(Rows &c, Row &r) {
  c.forgetful(1, 2);
  c.forgetful(1, r); // expected-error {{call to 'forgetful' has no verified lifetime contract}}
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
