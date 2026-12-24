// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <algorithm>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)
using V = std::vector<int>;

namespace [[clang::lifetime_checked]] app {
void fill() {
  V a{1, 2}, b{3};
  auto i = a.begin();
  std::fill(i, a.end(), a[0]);
  ++*i;
  std::fill(i, b.end(), 0); // expected-error {{cannot prove arguments belong to the same sequence}}
}

auto count() {
  V a{1}, b{2};
  auto n = std::count(a.cbegin(), a.cend(), 1);
  return n + std::count(a.cbegin(), b.cend(), 2); // expected-error {{cannot prove arguments belong to the same sequence}}
}

int find() {
  V a{1}, b{2};
  return *std::find(a.begin(), b.end(), 1); // expected-error {{cannot prove arguments belong to the same sequence}}
}

int find_result() {
  V a{1}, b{1};
  auto p = std::find(a.begin(), a.end(), b[0]);
  b.clear();
  ++*p;
  a.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

bool independent_pairs() {
  V a{1}, b{2};
  return std::equal(a.begin(), a.end(), b.begin(), b.end()) || std::equal(a.begin(), a.end(), b.cbegin());
}
bool first_pair() {
  V a{1}, b{2};
  return std::equal(a.begin(), b.end(), b.begin(), b.end()); // expected-error {{cannot prove arguments belong to the same sequence}}
}
bool second_pair() {
  V a{1}, b{2};
  return std::equal(a.begin(), a.end(), b.begin(), a.end()); // expected-error {{cannot prove arguments belong to the same sequence}}
}

void copy() {
  V a{1}, b{2};
  std::copy(a.begin(), b.end(), b.begin()); // expected-error {{cannot prove arguments belong to the same sequence}}
}
int copy_result() {
  V a{1}, b{2, 3};
  auto out = std::copy(a.cbegin(), a.cend(), b.begin());
  a.clear();
  ++*out;
  b.clear(); // expected-note {{dependency invalidated here}}
  return *out; // expected-error {{use of invalidated dependency}}
}

void selected(bool c) {
  V a{1}, b{2};
  V& v = c ? a : b;
  std::fill(v.begin(), v.end(), 0);
  std::fill(c ? a.begin() : b.begin(), c ? b.end() : a.end(), 0); // expected-error {{cannot prove arguments belong to the same sequence}}
}

void raw(int* first, int* last) { std::fill(first, last, 1); }
void mixed_raw() {
  V a{1}, b{2};
  raw(a.data(), b.data()); // expected-error {{cannot prove arguments belong to the same sequence}}
}
} // namespace app

// Never extend the arithmetic fast path's promise to a user comparison.
struct Key {};
bool operator==(int, Key);
[[clang::lifetime_checked]] bool user_comparison(V& v, Key const& k) {
  return std::find(v.begin(), v.end(), k) != v.end(); // expected-error {{has no verified lifetime contract}}
}
#else
// expected-no-diagnostics
#endif
