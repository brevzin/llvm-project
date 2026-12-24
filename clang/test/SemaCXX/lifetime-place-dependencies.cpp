// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -DBAD_NAMES -verify=decl %s

#ifdef BAD_NAMES
struct [[clang::depends_on(a, a)]] Duplicate {}; // decl-error {{duplicate or reserved dependency name}}
struct [[clang::depends_on(a, b), clang::sequence(c)]] Unknown {}; // decl-error {{sequence must name a dependency}}
struct [[clang::depends_on(x)]] Missing {
  [[clang::points_into(y)]] int *p; // decl-error {{expected a pointer mapped to a dependency}}
};
#endif

struct [[clang::depends_on(nodes, order), clang::sequence(order)]] Cursor {
  [[clang::points_into(nodes)]] int *pos;
  [[clang::points_into(order)]] int *link;

  // Require both, lend only nodes.
  [[clang::returns_from(this.nodes)]] int &read() const { return *pos; }
  [[clang::uses(this.nodes), clang::returns_from(this.nodes)]]
  int &peek() const { return *pos; }
  [[clang::uses(this.nodes)]] int wrong() const {
    return *link; // expected-error {{dependency use is not covered by 'uses'}}
  }
};

struct [[clang::owns(nodes, int, disjoint), clang::owns(order, int, disjoint)]] Map {
  [[clang::lifetime_checked(trusted, returns_from(order = this.order, nodes = this.nodes))]] Cursor begin();
  [[clang::lifetime_checked(trusted, invalidates(this.order))]] void rehash();
  [[clang::lifetime_checked(trusted, destroys(this.order, this.nodes))]] void clear();
};

struct [[clang::depends_on(data)]] View {
  [[clang::lifetime_checked(trusted, returns_from(x))]] View(int &x);
  [[clang::lifetime_checked(trusted, returns_from(nodes = this.data, order = this))]] Cursor begin();
};

// Same data, different traversals, or vice versa.
[[clang::lifetime_checked(trusted, returns_from(nodes = data.nodes, order = links.order))]]
Cursor mix(Map &data, Map &links);

namespace [[clang::lifetime_checked]] app {
struct [[clang::depends_on(a, b)]] Pair {
  [[clang::points_into(b)]] int *right;
  [[clang::points_into(a)]] int *left;
  Pair(int &x, int &y) : right(&y), left(&x) {}
  int &get() const { return *left; } // inspect-remark {{uses(this.a), returns_from(this.a)}}
};
int &live(int &x) {
  int y = 0;
  return Pair(x, y).get();
}
int &dead(int &x) {
  int y = 0;
  return Pair(y, x).get(); // expected-error {{result dependency is not covered}}
}
[[clang::same_sequence(i, j)]] // expected-error {{invalid lifetime contract}}
void missing_role(Pair i, Pair j) {}

template<class I>
[[clang::same_sequence(first, last), clang::returns_from(first)]]
I select(I first, I last) { return first; }

Cursor relay(Cursor i) { return i; } // inspect-remark {{inferred lifetime contract for 'relay': returns_from(i)}}
Cursor generic(Cursor i, Cursor j) { return select(i, j); } // inspect-remark {{same_sequence(i, j), returns_from(i)}}
int &peek(const Cursor &i) { return i.peek(); } // inspect-remark {{uses(i.nodes), returns_from(i.nodes)}}

Cursor from_view(View &v) { return v.begin(); } // inspect-remark {{returns_from(nodes = v.data, order = v)}}
void parent(int &x) {
  View v(x);
  auto i = v.begin();
  {
    View w(x);
    i = from_view(w);
  } // expected-note {{dependency invalidated here}}
  ++i.peek();
  ++i.read(); // expected-error {{use of invalidated dependency}}
}
void lifetimes() {
  Map m;
  auto i = relay(m.begin());
  int &x = i.read();
  m.rehash(); // expected-note {{dependency invalidated here}}
  ++x;
  ++peek(i);
  ++i.read(); // expected-error {{use of invalidated dependency 'order'}}
}
void both() {
  Map m;
  auto i = m.begin();
  auto j = i;
  m.clear(); // expected-note {{dependency invalidated here}}
  ++j.peek(); // expected-error {{use of invalidated dependency 'nodes'}}
}
void role() {
  Map a, b;
  auto i = generic(mix(a, b), b.begin());
  a.rehash();
  ++i.read();
  b.rehash(); // expected-note {{dependency invalidated here}}
  ++i.read(); // expected-error {{use of invalidated dependency}}
}
void shared_selection(bool c) {
  Map a, b;
  auto i = c ? a.begin() : b.begin();
  auto j = i;
  select(i, j);
}
void separate_selections(bool c) {
  Map a, b;
  auto i = c ? a.begin() : b.begin();
  auto j = c ? b.begin() : a.begin();
  select(i, j); // expected-error {{cannot prove arguments belong to the same sequence}}
}
void wrong_sequence() {
  Map a, b;
  select(a.begin(), mix(a, b)); // expected-error {{cannot prove arguments belong to the same sequence}}
}
void joined(bool c) {
  Map a, b;
  auto i = a.begin();
  if (c) i = mix(b, a);
  a.rehash();
  ++i.peek();
  b.clear(); // expected-note {{dependency invalidated here}}
  ++i.peek(); // expected-error {{use of invalidated dependency}}
}
[[clang::returns_from(nodes = i.order, order = i.nodes)]]
Cursor lie(Cursor i) {
  return i; // expected-error {{result dependency is not covered}}
}
[[clang::returns_from(nodes = i.nodes)]] // expected-error {{invalid lifetime contract}}
Cursor missing(Cursor i) { return i; }
[[clang::returns_from(origin(i))]] // expected-error {{invalid lifetime contract}}
int &ambiguous(Cursor i) { return i.read(); }
} // namespace app
