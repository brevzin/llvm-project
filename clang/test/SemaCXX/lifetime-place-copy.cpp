// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(state, int, disjoint)]] Entry {
  [[clang::lifetime_checked(trusted, destroys(other.state))]] Entry(Entry &other);
  [[clang::lifetime_checked(trusted)]] Entry(const Entry &);
  [[clang::lifetime_checked(trusted, returns_from(this))]] Entry& operator=(const Entry &);
};

// Copying has an effect, but not one that depends on the source's constness.
struct [[clang::owns(state, int, disjoint)]] Shared {
  [[clang::lifetime_checked(trusted, destroys(other.state))]] Shared(const Shared &other);
  [[clang::lifetime_checked(trusted, destroys(other.state), returns_from(this))]] Shared& operator=(const Shared &other);
};
struct [[clang::owns(state, int, disjoint)]] Assigned {
  [[clang::lifetime_checked(trusted)]] Assigned(const Assigned &);
  [[clang::lifetime_checked(trusted, returns_from(this))]] Assigned& operator=(const Assigned &);
  [[clang::lifetime_checked(trusted, returns_from(this))]] Assigned& operator=(Assigned &);
};
// An unconstrained constructor is a better match for a mutable source.
struct Greedy {
  Greedy(const Greedy &) = default;
  template<class T> Greedy(T &&);
};

template<class T>
struct [[clang::owns(data, T, disjoint)]] Batch {
  [[clang::lifetime_checked(trusted, copies(this.data, src.data))]] Batch(const Batch &src);
  [[clang::lifetime_checked(trusted, copies(this.data, src.data), returns_from(this))]]
  Batch &operator=(const Batch &src);
};

struct Opaque { Opaque(const Opaque &); };

namespace [[clang::lifetime_checked]] app {
Batch<Opaque> unknown(const Batch<Opaque> &b) {
  return b; // expected-error {{has no verified lifetime contract}}
}
Batch<Shared> copy(const Batch<Shared> &b) { // inspect-remark {{destroys(b.data.state)}}
  return b;
}
void replace(Batch<Shared> &a, const Batch<Shared> &b) { // inspect-remark {{destroys(a.data), destroys(b.data.state)}}
  a = b;
}
// The implementation chooses how to spell its source expression. Don't guess.
Batch<Entry> divergent(const Batch<Entry> &b) {
  return b; // expected-error {{element copy depends on whether its source is const}}
}
Batch<Greedy> greedy(const Batch<Greedy> &b) {
  return b; // expected-error {{element copy depends on whether its source is const}}
}
void divergent(Batch<Assigned> &a, const Batch<Assigned> &b) {
  a = b; // expected-error {{element copy depends on whether its source is const}}
}
} // namespace app
