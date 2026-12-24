// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

template <class I> [[clang::lifetime_checked(infer)]]
I copy_loop(I first, I last, I out) { // inspect-remark {{same_sequence(first, last), returns_from(out)}}
  for (; first != last; ++first, (void)++out)
    *out = *first;
  return out;
}

// No checked use of this otherwise unsupported specialization.
struct Legacy {
  int &operator*();
  Legacy &operator++();
  bool operator!=(Legacy) const;
};
void unchecked(Legacy a, Legacy b, Legacy c) { copy_loop(a, b, c); }

struct [[clang::lifetime_region(items)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *data();
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *end();
  [[clang::lifetime_checked(trusted, invalidates(this.items))]] void reset();
};
namespace [[clang::lifetime_checked]] checked {
void mismatch() {
  Buffer a, b;
  copy_loop(a.data(), b.end(), b.data()); // expected-error {{cannot prove arguments belong to the same sequence}}
}
void result() {
  Buffer a, b;
  auto p = copy_loop(a.data(), a.end(), b.data());
  a.reset();
  ++*p;
  b.reset(); // expected-note {{dependency invalidated here}}
  ++*p; // expected-error {{use of invalidated dependency}}
}
} // namespace checked
