// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct tag_t {};
inline constexpr tag_t tag{};

struct [[clang::depends_on(target)]] Ref {
  [[clang::points_into(target)]] const int *p;
  [[clang::lifetime_checked(trusted, returns_from(x))]] Ref(const int &x);
  [[clang::returns_from(this.target)]] const int &get() const { return *p; }
};

template<class T>
struct [[clang::owns(items, T, disjoint)]] Bag {
  [[clang::lifetime_checked(trusted, empty(this.items))]] Bag();
  template<class R>
  [[clang::lifetime_checked(trusted, copies(this.items, range))]] Bag(tag_t, R &&range);

  [[clang::lifetime_checked(trusted, returns_from(this.items))]] T &operator[](unsigned i);
  [[clang::lifetime_checked(trusted, clears(this.items))]] void clear();
  [[clang::lifetime_checked(trusted, destroys(this.items), returns_from(this.items))]] T &replace();
  T *begin();
  const T *begin() const;
};

// Three views of the same integers: by reference, by value, and as handles.
struct [[clang::lifetime_handle]] Window {
  int *p;
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Window(Bag<int> &b);
  [[clang::lifetime_checked]] int *begin() const { return p; }
};
struct [[clang::depends_on(items)]] Values {
  struct [[clang::depends_on(items)]] iterator {
    [[clang::points_into(items)]] int *p;
    [[clang::lifetime_checked]] int operator*() const { return *p; }
  };
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Values(Bag<int> &b);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] iterator begin();
};
struct [[clang::depends_on(items)]] Refs {
  struct [[clang::depends_on(items)]] iterator {
    [[clang::lifetime_checked(trusted, returns_from(this.items))]] Ref operator*() const;
  };
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Refs(Bag<int> &b);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] iterator begin();
};

struct [[clang::depends_on(items)]] Unchecked {
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Unchecked(Bag<int> &b);
  int *begin();
};
// Reading an element replaces the storage that the next one would be in.
struct [[clang::lifetime_handle]] Draining {
  struct [[clang::lifetime_handle]] iterator {
    Bag<int> *p;
    [[clang::lifetime_checked(effects_of)]] int &operator*() { return p->replace(); }
  };
  [[clang::lifetime_checked(trusted, returns_from(b))]] Draining(Bag<int> &b);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] iterator begin();
};

// Each element refers to a member of the iterator, itself a temporary.
struct [[clang::depends_on(items)]] Stash {
  struct [[clang::depends_on(items)]] cursor {
    [[clang::lifetime_checked(trusted, returns_from(target = this))]] Ref operator*() const;
  };
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Stash(Bag<int> &b);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] cursor begin();
};

// Projections run when an element is read, on whatever the range yields.
template<class F>
struct [[clang::depends_on(items)]] Mapped {
  struct [[clang::depends_on(items, parent)]] iterator {
    using argument = int &;
    [[clang::lifetime_checked(trusted, yields(this.items, argument))]] decltype(auto) operator*() const { return (*f)(*p); }
    F *f;
    int *p;
  };
  [[clang::lifetime_checked(trusted, bound(this), returns_from(items = this.items, parent = this))]] iterator begin();
};
template<class F>
[[clang::lifetime_checked(trusted, maps(b, f))]] Mapped<F> map(Bag<int> &b, F &&f);

// A handle can instead refer to the owner. Its elements belong to that owner.
struct [[clang::lifetime_handle]] Whole {
  Bag<int> *p;
  [[clang::lifetime_checked(trusted, returns_from(b))]] Whole(Bag<int> &b);
};
template<class F>
[[clang::lifetime_checked(trusted, maps(w, f))]] Mapped<F> map(Whole w, F &&f);

// Here the element type can tell which reference the range yields.
struct [[clang::owns(state, int, disjoint)]] Entry {
  [[clang::lifetime_checked(trusted, destroys(e.state))]] Entry(Entry &e);
  [[clang::lifetime_checked(trusted)]] Entry(const Entry &);
};
struct Unknown { Unknown(const int &); };

namespace [[clang::lifetime_checked]] app {
// inspect-remark@+1 {{stores(result.items, b.items)}}
Bag<Ref> collect(Bag<int> &b) { return Bag<Ref>(tag, b); }
// inspect-remark@+1 {{stores(result.items, b.items)}}
Bag<Ref> relay(Bag<int> &b) { return collect(b); }
// inspect-remark@+1 {{stores(result.items, origin(w))}}
Bag<Ref> through(Window w) { return Bag<Ref>(tag, w); }

int references() {
  Bag<int> a, b;
  auto x = relay(a);
  auto y = through(b);
  a.clear(); // expected-note {{dependency invalidated here}}
  int n = y[0].get();
  return n + x[0].get(); // expected-error {{use of invalidated dependency}}
}
int owned_values() {
  Bag<int> a;
  Bag<int> x(tag, a), y(tag, Values(a));
  a.clear();
  return x[0] + y[0];
}
int handles() {
  Bag<int> a;
  Bag<Ref> x(tag, Refs(a));
  int n = x[0].get();
  a.clear(); // expected-note {{dependency invalidated here}}
  return n + x[0].get(); // expected-error {{use of invalidated dependency}}
}
void temporaries() {
  Bag<int> a;
  Bag<Ref> x(tag, Values(a)); // expected-error {{stored dependency refers to a temporary element of the range}}
  // expected-note@-1 {{each 'int' is destroyed before the next is read}}
}
void stale() {
  Bag<int> a;
  Window w(a);
  a.clear(); // expected-note {{dependency invalidated here}}
  Bag<int> x(tag, w); // expected-error {{use of invalidated dependency}}
}
Bag<Ref> escape() {
  Bag<int> a;
  return Bag<Ref>(tag, a); // expected-error {{stored dependency escapes its source}}
}

// Copying descriptors keeps each one's own source. Their old slots can go.
int descriptors() {
  Bag<int> a, b;
  Bag<Ref> x(tag, a);
  Bag<Ref> y(tag, x);
  x.clear();
  int n = y[0].get();
  a.clear(); // expected-note {{dependency invalidated here}}
  return n + y[0].get(); // expected-error {{use of invalidated dependency}}
}
Bag<Ref> copy(const Bag<Ref> &x) { // inspect-remark {{stores(result.items, origin(x.items[all])), reads(x.items[all])}}
  return Bag<Ref>(tag, x);
}

// The iterator, not the contract, says whether the source is const.
Bag<Entry> from_mutable(Bag<Entry> &b) { // inspect-remark {{destroys(b.items.state)}}
  return Bag<Entry>(tag, b);
}
Bag<Entry> from_const(const Bag<Entry> &b) { // inspect-remark {{inferred lifetime contract for 'from_const': none}}
  return Bag<Entry>(tag, b);
}

void unknown_element(Bag<int> &b) {
  Bag<Unknown> x(tag, b); // expected-error {{call to 'Unknown' has no verified lifetime contract}}
}
void unknown_range(Bag<int> &b) {
  Bag<int> x(tag, Unchecked(b)); // expected-error {{call to 'begin' has no verified lifetime contract}}
}
void effectful_read(Bag<int> &b) {
  Bag<int> x(tag, Draining(b)); // expected-error {{reading a range element must be lifetime-neutral}}
}
Bag<Ref> stashed(Bag<int> &b) {
  return Bag<Ref>(tag, Stash(b)); // expected-error {{stored dependency refers to the range's iterator}}
}

void projected_value(Bag<int> &b) {
  auto copies = map(b, [](int &i) { return i; });
  Bag<int> x(tag, copies);
  b.clear();
  ++x[0];
}
void projected_temporary(Bag<int> &b) {
  auto copies = map(b, [](int &i) { return i; }); // expected-note {{each 'int' is destroyed before the next is read}}
  Bag<Ref> x(tag, copies); // expected-error {{stored dependency refers to a temporary element of the range}}
}
int projected_reference() {
  Bag<int> a, b;
  Bag<Ref> x(tag, map(a, [](int &i) -> int & { return i; }));
  Bag<Ref> y(tag, map(a, [&](int &) -> int & { return b[0]; }));
  Bag<Ref> z(tag, map(a, [](int &i) { return Ref(i); }));
  int n = x[0].get() + z[0].get();
  a.clear(); // expected-note {{dependency invalidated here}}
  n += y[0].get(); // This one depends on b.
  return n + z[0].get(); // expected-error {{use of invalidated dependency}}
}
int projected_owner() {
  Bag<int> a;
  Bag<Ref> x(tag, map(Whole(a), [](int &i) -> int & { return i; }));
  int n = x[0].get();
  a.clear(); // expected-note {{dependency invalidated here}}
  return n + x[0].get(); // expected-error {{use of invalidated dependency}}
}
void projected_local(Bag<int> &b) {
  Bag<Ref> x(tag, map(b, [](int i) -> const int & { return i; })); // expected-warning {{reference to stack memory}} expected-error {{projection result depends on transient storage}}
}
void projected_effect(Bag<int> &b, Bag<int> &other) {
  Bag<int> x(tag, map(b, [&](int &) -> int & { return other.replace(); })); // expected-error {{deferred call must be lifetime-neutral}}
}

// A different descriptor type is converted from each entry's own source.
struct [[clang::depends_on(target)]] Other {
  [[clang::lifetime_checked(trusted, returns_from(origin(r)))]] Other(const Ref &r);
  [[clang::lifetime_checked(trusted, returns_from(this.target))]] const int &get() const;
};
int converted(bool some) {
  Bag<int> a;
  Bag<Ref> x(tag, a), none;
  Bag<Other> y(tag, x), z(tag, none);
  x.clear();
  int n = y[0].get();
  if (some)
    return n;
  a.clear(); // expected-note {{dependency invalidated here}}
  return y[0].get(); // expected-error {{use of invalidated dependency}}
}
} // namespace app
