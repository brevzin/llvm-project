// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <ranges>
#include <span>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using V = std::vector<int>;

void temporary() {
  V v{1, 2, 3};
  auto even = [](int i) { return i % 2 == 0; };
  auto i = std::views::filter(v, even).begin(); // expected-note {{borrow invalidated here}}
  int x = *i; // Only reads the current position, not the predicate.
  (void)x;
  ++i; // expected-error {{use of invalidated borrow}}
}

void alive() {
  V v{1, 2, 3};
  auto even = [](int i) { return i % 2 == 0; };
  auto f = std::views::filter(v, even);
  auto i = f.begin();
  ++i;
  auto j = std::span(v).begin();
  ++j;
  int& x = *std::views::filter(v, even).begin();
  ++x;
}

void base() {
  V v{1, 2};
  auto f = std::views::filter(v, [](int i) { return i > 0; });
  auto i = f.begin();
  v.clear(); // expected-note {{borrow invalidated here}}
  ++i; // expected-error {{use of invalidated borrow}}
}

int expired_elements() {
  V v{2, 4};
  auto f = std::views::filter(v, [](int n) { return n > 0; });
  auto i = f.begin();
  v.clear(); // expected-note {{borrow invalidated here}}
  return *i; // expected-error {{use of invalidated borrow}}
}

void capture() {
  V v{1};
  (void)std::views::filter(v, [&](int) { v.clear(); return true; }); // expected-error {{expected a captureless scalar predicate}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
