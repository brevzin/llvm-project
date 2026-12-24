// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(items, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &front();
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};

// One region, no alternative pack. The same contract forwards zero or more
// arguments and selects a constructor independently of the storage primitive.
template <class T> struct [[clang::owns(value, T)]] Slot {
  template <class... Args>
  [[clang::lifetime_checked(trusted, destroys(this.value),
                            constructs(this.value, args...), returns_from(this.value))]]
  T &put(Args &&...args);
};

struct Effect {
  int saved;
  [[clang::destroys(b.items)]]
  Effect(Buffer &b, int &x) : saved(x) { b.clear(); }
  [[clang::lifetime_checked]]
  Effect(Buffer &b, int &&x) : saved(x) {}
  Effect(Buffer &, const int &);
};

struct NeedsSeparation {
  [[clang::destroys(b.items), clang::disjoint(b.items, x)]]
  NeedsSeparation(Buffer &b, int &x) { b.clear(); ++x; }
};

struct Unchecked { Unchecked(); };
struct Stored { int &x; Stored(int &x) : x(x) {} };
struct Converts { operator int() const; };
struct FromInt {
  int saved;
  [[clang::lifetime_checked]] explicit FromInt(int x) : saved(x) {}
};
struct DefaultArg { [[clang::lifetime_checked]] explicit DefaultArg(int = 1) {} };

struct ReplaceSelf {
  [[clang::lifetime_checked(trusted, destroys(s.value))]]
  ReplaceSelf(Slot<ReplaceSelf> &s);
};
struct Cycle;
struct [[clang::owns(next, Cycle)]] Cycle {
  [[clang::lifetime_checked(trusted, constructs(this.next))]] Cycle();
};

struct Heap;
struct ClearHeap {
  [[clang::lifetime_checked(trusted, invalidates(h.slots))]] ClearHeap(Heap &h);
};
struct [[clang::lifetime_region(slots)]] Heap {
  [[clang::lifetime_checked(trusted, returns_from(this.slots))]] Slot<ClearHeap> &slot();
};

namespace [[clang::lifetime_checked]] app {
void overloads() {
  Slot<Effect> slot;
  Buffer b;
  int &x = b.front();
  slot.put(b, 42);
  ++x;
  auto &fresh = slot.put(b, x); // expected-note {{dependency invalidated here}}
  ++fresh.saved;
  ++x; // expected-error {{use of invalidated dependency}}
}

void const_overload() {
  Slot<Effect> slot;
  Buffer b;
  const int x = 42;
  slot.put(b, x); // expected-error {{call to 'Effect' has no verified lifetime contract}}
}

void precondition() {
  Slot<NeedsSeparation> slot;
  Buffer a, b;
  slot.put(a, b.front());
  slot.put(b, b.front()); // expected-error {{cannot prove arguments are disjoint}}
}

[[clang::lifetime_checked]] void hidden_effect(Buffer &b, int &x) {
  Slot<Effect> slot;
  slot.put(b, x); // expected-error {{invalidation is not covered by the function contract}}
}

[[clang::destroys(b.items)]] void declared_effect(Buffer &b, int &x) {
  Slot<Effect> slot;
  slot.put(b, x);
}

void dangling_source() {
  Slot<int> slot;
  int &old = slot.put(42);
  slot.put(old); // expected-error {{construction argument may be invalidated before use}}
}

void by_value_still_loads_after_destruction() {
  Slot<FromInt> slot;
  auto &old = slot.put(42);
  slot.put(old.saved); // expected-error {{construction argument may be invalidated before use}}
}

void replace_self() {
  Slot<ReplaceSelf> slot;
  slot.put(slot); // expected-error {{constructor may invalidate its destination storage}}
}

void recursive() {
  Cycle c; // expected-error {{recursive delegated construction}}
}

void dangling_destination() {
  Heap heap;
  heap.slot().put(heap); // expected-error {{constructor may invalidate its destination storage}}
}

void unknown() {
  Slot<Unchecked> slot;
  slot.put(); // expected-error {{has no verified lifetime contract}}
}
void stored_borrow() {
  Slot<Stored> slot;
  int x = 0;
  slot.put(x); // expected-error {{has no verified lifetime contract}}
}
void conversion() {
  Slot<FromInt> slot;
  Converts x;
  slot.put(x); // expected-error {{unsupported delegated construction or argument conversion}}
}
void default_arg() {
  Slot<DefaultArg> slot;
  slot.put(); // expected-error {{unsupported delegated construction or argument conversion}}
}

struct Liar {
  [[clang::lifetime_checked]] Liar(Buffer &b) { b.clear(); } // expected-error {{invalidation is not covered by the function contract}}
};
[[clang::destroys(b.items)]] int clear(Buffer &b) { b.clear(); return 0; }
struct HiddenInitializer {
  int n;
  [[clang::lifetime_checked]] HiddenInitializer(Buffer &b) : n(clear(b)) {} // expected-error {{invalidation is not covered by the function contract}}
};
} // namespace app
