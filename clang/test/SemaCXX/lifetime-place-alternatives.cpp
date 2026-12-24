// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -DBAD_PACK -verify=pack %s

#ifdef BAD_PACK
template <class... Ts>
struct [[clang::owns(items, Ts)]] Unexpanded {}; // pack-error {{unexpanded parameter pack}}
struct [[clang::owns(items, int...)]] NonPack {}; // pack-error {{pack expansion does not contain}}
#else

struct [[clang::owns(values, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, destroys(this.values))]] void reset();
  [[clang::lifetime_checked(trusted, returns_from(this.values))]] int &front();
};

// The dispatch primitive promises to invoke just the active arm. Force
// instantiation of each possible call without implementing the storage here.
template <class Tag, class... Ts> struct [[clang::owns(arms, Ts...)]] Choice {
  template <class T> T &get();
  template <class F>
  [[clang::lifetime_checked(trusted, invokes_one(f, self.arms...))]]
  void dispatch(this Choice &self, F &&f) {
    if (false)
      (f(self.template get<Ts>()), ...);
  }
  template <class T, unsigned I>
  [[clang::lifetime_checked(trusted, destroys(this.arms...),
                            constructs(this.arms[I]), returns_from(this.arms[I]))]]
  T &select();
};

using C = Choice<void, Buffer, int>;
[[clang::lifetime_checked(trusted, returns_from(c.arms[0]))]] Buffer &buffer(C &c);
[[clang::lifetime_checked(trusted, returns_from(c.arms[1]))]] int &integer(C &c);

template <class F>
[[clang::lifetime_checked(trusted, invokes_one(fn, c.arms...))]]
void route(F &&fn, C &c) { c.dispatch(fn); }

namespace [[clang::lifetime_checked]] app {
void after(C &c, int &x) {
  c.dispatch([](auto &item) {
    if constexpr (requires { item.reset(); })
      item.reset();
  });
  ++x; // expected-note {{dependency must survive the callback for this use}}
}
void forwarded(C &c, int &x) { after(c, x); }

void conflict() {
  C c;
  forwarded(c, buffer(c).front()); // expected-error {{callback may invalidate a dependency used after invocation}}
}
void siblings() {
  C c;
  after(c, integer(c));
}

[[clang::destroys(c.arms[0].values)]]
void fixed(C &c, int &x) {
  c.dispatch([](auto &item) {
    if constexpr (requires { item.reset(); })
      item.reset(); // expected-note {{dependency invalidated here}}
  });
  ++x; // expected-error {{use of invalidated dependency}}
}

void replacement() {
  Choice<void, int, int> c;
  auto &first = c.select<int, 0>();
  auto &second = c.select<int, 1>(); // expected-note {{dependency invalidated here}}
  ++second;
  ++first; // expected-error {{use of invalidated dependency}}
}

void wrong_type() {
  Choice<void, double, int> c;
  c.select<int, 0>(); // expected-error {{has no verified lifetime contract}}
}

void unknown(int &);
void unchecked_arm(C &c) {
  route([](auto &item) { // expected-note {{in checked call here}}
    if constexpr (__is_same(decltype(item), int &))
      unknown(item); // expected-error {{has no verified lifetime contract}}
  }, c);
}
} // namespace app

// A product, not a sum. Both packs are live at once, and expansion applies
// to the type-id, not just the class template's trailing arguments.
template <class T> struct Cell { T value; };
template <class... Ts>
struct [[clang::owns(items, Ts...), clang::owns(copies, Cell<Ts>..., disjoint)]] Product {
  static_assert((__is_trivially_destructible(Cell<Ts>) && ...));

  template <int I> [[clang::lifetime_checked(trusted, returns_from(this.items[I]))]]
  int &get();
  [[clang::lifetime_checked(trusted, returns_from(this.copies[0].value))]] int &copy();
  [[clang::lifetime_checked(trusted, destroys(this.items[1]))]] void drop_second();
  [[clang::lifetime_checked(trusted, destroys(this.items...))]] void drop_all();
};
using Pair = Product<int, int>;

[[clang::lifetime_checked]] void separate_indices() {
  Pair p;
  int &a = p.get<0>(), &b = p.get<1>();
  p.drop_second(); // expected-note {{dependency invalidated here}}
  ++a;
  ++b; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]] void separate_packs() {
  Pair p;
  int &a = p.get<0>(), &copy = p.copy();
  p.drop_all(); // expected-note {{dependency invalidated here}}
  ++copy;
  ++a; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]] void bad_index() {
  Pair p;
  p.get<2>(); // expected-error {{has no verified lifetime contract}}
}

static_assert(sizeof(Product<int>));
[[clang::destroys(p.items)]] // expected-error {{invalid lifetime contract}}
void missing_index(Product<int> &p) {}

[[clang::destroys(p.missing...)]] // expected-error {{invalid lifetime contract}}
void missing_pack(Pair &p) {}

// A pack of owned regions is not a promise about the physical representation.
struct Unknown { ~Unknown(); };
template <class... Ts> struct [[clang::owns(parts, Ts...)]] Mixed { Unknown u; };
[[clang::lifetime_checked]] void hidden_cleanup() {
  Mixed<int> m; // expected-error {{owner destruction is not known to be confined}}
}
#endif
