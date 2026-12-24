// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(values, int, disjoint)]] Source {
  [[clang::lifetime_checked(trusted)]] Source();
  [[clang::lifetime_checked(trusted, transfers(s.values, this.values))]] Source(Source &&s);
  [[clang::lifetime_checked(trusted, destroys(this.values))]] void reset();
};
struct [[clang::lifetime_handle]] View {
  int *p;
  [[clang::lifetime_checked(trusted, returns_from(s.values))]] View(Source &s);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int &get();
};
struct [[clang::owns(entries, View, disjoint)]] List {
  [[clang::lifetime_checked(trusted, empty(this.entries))]] List();
  [[clang::lifetime_checked(trusted, copies(this.entries, src.entries))]] List(const List &src);
  [[clang::lifetime_checked(trusted, transfers(src.entries, this.entries))]] List(List &&src);
  template <class T> using Move = T &&;
  template <class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.entries, args...),
                            relocates(this.entries, Move), returns_from(this.entries))]]
  View &append(Args &&...args);
  [[clang::lifetime_checked(trusted, returns_from(this.entries))]] View &read();
  [[clang::lifetime_checked(trusted, returns_from(this.entries))]] View &at(unsigned i);
  [[clang::lifetime_checked(trusted, clears(this.entries))]] void clear();
};

[[clang::lifetime_checked(trusted, returns_from(list.entries))]] View &free_slot(List &list);
struct Slots {
  [[clang::lifetime_checked(trusted, returns_from(list.entries))]] static View &get(List &list);
};
struct [[clang::owns(entries, View, disjoint)]] ExplicitList {
  [[clang::lifetime_checked(trusted, empty(this.entries))]] ExplicitList();
  [[clang::lifetime_checked(trusted, returns_from(self.entries))]] View &at(this ExplicitList &self);
};

struct Bundle { List left, right; };
struct Index { Source data; List links; };
template<class T>
[[clang::lifetime_checked(trusted, returns_from(t))]] T&& take(T& t);

namespace [[clang::lifetime_checked]] app {
Index create() { // inspect-remark {{stores(result.links.entries, result.data.values)}}
  Index i;
  i.links.append(i.data);
  return i;
}
Index forward() { return create(); } // inspect-remark {{stores(result.links.entries, result.data.values)}}
void returned() {
  auto x = forward();
  auto y = create();
  x.data.reset(); // expected-note {{dependency invalidated here}}
  ++y.links.read().get();
  ++x.links.read().get(); // expected-error {{use of invalidated dependency}}
}
List clone(const List &src) { // inspect-remark {{stores(result.entries, origin(src.entries[all])), reads(src.entries[all])}}
  return src;
}
void snapshot() {
  Source a, b;
  List x;
  x.append(a);
  x.append(b);
  List y = clone(x);
  x.clear();
  ++y.at(1).get();
  a.reset(); // expected-note {{dependency invalidated here}}
  ++y.at(0).get(); // expected-error {{use of invalidated dependency}}
}
void copy_bundle() {
  Source a, b;
  Bundle p{{}, {}};
  p.left.append(a);
  p.right.append(b);
  Bundle q = p;
  p.left.clear();
  ++q.left.read().get();
  b.reset(); // expected-note {{dependency invalidated here}}
  ++q.right.read().get(); // expected-error {{use of invalidated dependency}}
}
void independent_fields() {
  Source a, b;
  Bundle p{{}, {}};
  p.left.append(a);
  p.right.append(b);
  Bundle q = take(p);
  a.reset(); // expected-note {{dependency invalidated here}}
  ++q.right.read().get();
  ++q.left.read().get(); // expected-error {{use of invalidated dependency}}
}
void source_dies() {
  Source s;
  List list;
  list.append(s);
  s.reset(); // expected-note {{dependency invalidated here}}
  ++list.read().get(); // expected-error {{use of invalidated dependency}}
}
void slot_dies() {
  Source s;
  List list;
  View &v = list.append(s);
  View copy = v;
  int &x = v.get();
  list.clear(); // expected-note {{dependency invalidated here}}
  ++x;
  ++copy.get();
  ++v.get(); // expected-error {{use of invalidated dependency}}
}
void uncertain_source(bool c) {
  Source a, b;
  List list;
  if (c)
    list.append(a);
  else
    list.append(b);
  a.reset(); // expected-note {{dependency invalidated here}}
  ++list.read().get(); // expected-error {{use of invalidated dependency}}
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

void remember(List &out, Source &s) { // inspect-remark {{stores(out.entries, s.values)}}
  out.append(s);
}
void reordered(Source &s, List &out) { // inspect-remark {{stores(out.entries, s.values)}}
  remember(out, s);
}
void relay() {
  Source s;
  List list;
  reordered(s, list);
  s.reset(); // expected-note {{dependency invalidated here}}
  ++list.read().get(); // expected-error {{use of invalidated dependency}}
}
void escape(List &out) {
  Source local;
  remember(out, local);
} // expected-error {{stored dependency escapes its source}}
void transient(List &out) {
  Source local;
  remember(out, local);
  out.clear();
}

[[clang::lifetime_checked(invalidates(out.entries), disjoint(out, s),
                          stores(out.entries, s.values))]]
void declared(List &out, Source &s) { out.append(s); }

[[clang::lifetime_checked(invalidates(out.entries), disjoint(out, s))]]
void missing(List &out, Source &s) {
  out.append(s);
} // expected-error {{stored dependency is not covered by 'stores'}}

[[clang::lifetime_checked(invalidates(out.entries), disjoint(out, a),
                          stores(out.entries, b.values))]]
void wrong(List &out, Source &a, Source &b) {
  out.append(a);
} // expected-error {{stored dependency is not covered by 'stores'}}

[[clang::lifetime_checked(clears(out.entries))]]
void not_always(List &out, bool c) {
  if (c) out.clear();
} // expected-error {{entry contents may survive the declared clear}}

void combined_sources() {
  Source a, b;
  List list;
  list.append(a);
  list.append(b);
  a.reset(); // expected-note {{dependency invalidated here}}
  ++list.at(1).get(); // expected-error {{use of invalidated dependency}}
}
void via_helpers() {
  Source a, b;
  List list;
  remember(list, a);
  reordered(b, list);
  a.reset(); // expected-note {{dependency invalidated here}}
  ++list.at(1).get(); // expected-error {{use of invalidated dependency}}
}
void replaced_descriptor() {
  Source a, b;
  List list;
  View &slot = list.append(a);
  int &old_target = slot.get();
  list.at(0) = View(b); // expected-note {{dependency invalidated here}}
  ++old_target;
  ++list.at(0).get();
  ++slot.get(); // expected-error {{use of invalidated dependency}}
}
// Only implicit-object member accessors support descriptor replacement.
void replaced_through_free_function() {
  Source a, b;
  List list;
  list.append(a);
  free_slot(list) = View(b); // expected-error {{unsupported CallExpr}}
}
void replaced_through_static_member() {
  Source a, b;
  List list;
  list.append(a);
  Slots::get(list) = View(b); // expected-error {{unsupported CallExpr}}
}
void replaced_through_explicit_object() {
  Source b;
  ExplicitList list;
  list.at() = View(b); // expected-error {{unsupported CallExpr}}
}
View first(List &list) { return list.at(0); } // inspect-remark {{reads(list.entries[*]), returns_from(origin(list.entries[*]))}}
View &first_ref(List &list) { return list.at(0); } // inspect-remark {{slot(list.entries), returns_from(origin(list.entries[*]))}}
void slots(List &list) {
  auto copy = first(list);
  auto &slot = first_ref(list);
  list.clear(); // expected-note {{dependency invalidated here}}
  ++copy.get();
  ++slot.get(); // expected-error {{use of invalidated dependency}}
}
List build(Source &s) { // inspect-remark {{stores(result.entries, s.values)}}
  List result;
  result.append(s);
  return result;
}
void returned_owner() {
  Source s;
  auto v = build(s);
  s.reset(); // expected-note {{dependency invalidated here}}
  ++v.read().get(); // expected-error {{use of invalidated dependency}}
}
List bad_owner() {
  Source local;
  List result;
  result.append(local);
  return result; // expected-error {{stored dependency escapes its source}}
}
[[clang::lifetime_checked]] void unknown(List &out) {
  ++out.read().get(); // expected-error {{cannot read unknown incoming element dependencies}}
}
} // namespace app
