// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <algorithm>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)
using V = std::vector<int>;

namespace [[clang::lifetime_checked]] app {
void aliases() {
  V v{1, 2}, w{3};
  auto f = std::for_each(v.begin(), v.end(), [&](int& x) {
    ++x;
    ++v.front();
    w.clear();
  });
  f(v[0]); // the returned closure still has its actual captures
}

auto clearer(V& target) { return [&target](auto&) { target.clear(); }; }
void instances() {
  V v{1, 2}, w{3};
  auto a = clearer(v), b = clearer(w);
  static_assert(__is_same(decltype(a), decltype(b)));
  std::for_each(v.begin(), v.end(), b);
  std::for_each(v.begin(), v.end(), a); // expected-error {{callback may invalidate a dependency used after invocation}}
}

int continuation() {
  V v{1}, w{2};
  int& y = w[0];
  std::for_each(v.begin(), v.end(), [&](int& x) { // expected-note {{dependency invalidated here}}
    ++x;
    w.clear();
  });
  return y; // expected-error {{use of invalidated dependency}}
}

void invalid_pair() {
  V v{1}, w{2};
  std::for_each(v.begin(), w.end(), [](int& x) { ++x; }); // expected-error {{cannot prove arguments belong to the same sequence}}
}

void in_place() {
  V v{1, 2};
  auto i = std::transform(v.begin(), v.end(), v.begin(), [](int x) { return x * 2; });
  if (i != v.end())
    ++*i;
}

void invalid_input() {
  V v{1}, w{2};
  std::transform(v.begin(), v.end(), w.begin(), [&](int x) { // expected-error {{callback may invalidate a dependency used after invocation}}
    v.clear();
    return x;
  });
}
void invalid_output() {
  V v{1}, w{2};
  std::transform(v.begin(), v.end(), w.begin(), [&](int x) { // expected-error {{callback may invalidate a dependency used after invocation}}
    w.clear();
    return x;
  });
}
void invalid_second_input() {
  V v{1}, w{2};
  std::transform(v.begin(), v.end(), w.begin(), v.begin(), [&](int x, int y) { // expected-error {{callback may invalidate a dependency used after invocation}}
    w.clear();
    return x + y;
  });
}
int result() {
  V v{1}, w{2}, dst{3, 4};
  auto p = std::transform(v.begin(), v.end(), w.begin(), dst.begin(), [](int x, int y) { return x + y; });
  v.clear();
  w.clear();
  ++*p;
  dst.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}
} // namespace app

// expected-note@* 4 {{dependency must survive the callback for this use}}
#else
// expected-no-diagnostics
#endif
