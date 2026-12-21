// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)
using V = std::vector<int>;

namespace [[clang::lifetime_checked]] app {
void move_construct() {
  V a{42};
  int& x = a[0];
  V b(std::move(a));
  a.push_back(1);
  ++x;
  b.clear(); // expected-note {{borrow invalidated here}}
  ++x; // expected-error {{use of invalidated borrow}}
}

void move_assign() {
  V a{1}, b{2};
  int* p = a.data();
  int& old = b[0];
  b = std::move(a); // expected-note {{borrow invalidated here}}
  a.clear();
  ++*p;
  ++old; // expected-error {{use of invalidated borrow}}
}

void through_two_moves() {
  V a{1}, c;
  auto i = a.begin();
  {
    V b = std::move(a);
    c = std::move(b);
  }
  if (i != c.end())
    ++*i;
  c.clear(); // expected-note {{borrow invalidated here}}
  ++*i; // expected-error {{use of invalidated borrow}}
}

void old_sequence() {
  V a{1};
  auto i = a.begin();
  V b = std::move(a);
  a.push_back(2);
  if (i != a.end()) // expected-error {{cannot prove arguments belong to the same sequence}}
    ++*i;
}

void swap_both() {
  V a{1}, b{2};
  auto& x = a[0];
  auto& y = b[0];
  a.swap(b);
  std::swap(a, b);
  a.clear(); // expected-note {{borrow invalidated here}}
  ++y;
  ++x; // expected-error {{use of invalidated borrow}}
}

void self_move() {
  V a{1};
  auto& ref = a;
  auto& x = a[0];
  a = std::move(ref); // expected-note {{borrow invalidated here}}
  ++x; // expected-error {{use of invalidated borrow}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
