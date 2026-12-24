// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(state, int, disjoint)]] Entry {
  [[clang::lifetime_checked(trusted, destroys(other.state))]] Entry(Entry &other);
  [[clang::lifetime_checked(trusted)]] Entry(const Entry &);
  [[clang::lifetime_checked(trusted, from(this))]] Entry& operator=(const Entry &);
};

template<class T>
struct [[clang::owns(data, T, disjoint)]] Batch {
  using reference = T&;
  [[clang::lifetime_checked(trusted, copies(src.data, reference))]] Batch(const Batch &src);
  [[clang::lifetime_checked(trusted, copies(src.data, reference), from(this))]]
  Batch &operator=(const Batch &src);
};

struct [[clang::owns(data, Entry, disjoint)]] Snapshot {
  [[clang::lifetime_checked(trusted, copies(src.data))]] Snapshot(const Snapshot &src);
};

struct Opaque { Opaque(const Opaque &); };

namespace [[clang::lifetime_checked]] app {
Batch<Opaque> unknown(const Batch<Opaque> &b) {
  return b; // expected-error {{has no verified lifetime contract}}
}
Batch<Entry> copy(const Batch<Entry> &b) { // inspect-remark {{destroys(b.data.state)}}
  return b;
}
void replace(Batch<Entry> &a, const Batch<Entry> &b) { // inspect-remark {{destroys(a.data), destroys(b.data.state)}}
  a = b;
}
Snapshot snapshot(const Snapshot &s) { // inspect-remark {{inferred lifetime contract for 'snapshot': none}}
  return s;
}
} // namespace app
