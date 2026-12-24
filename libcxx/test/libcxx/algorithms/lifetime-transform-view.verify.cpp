// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <ranges>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using V = std::vector<int>;

auto index_into(V& v) {
  return [&v](int i) -> int& { return v[i]; };
}

void base() {
  V indices{0, 1}, values{10, 20};
  auto view = std::views::transform(indices, index_into(values));
  auto i = view.begin();
  int& x = *i;
  indices.clear(); // expected-note {{dependency invalidated here}}
  ++x;
  ++i; // expected-error {{use of invalidated dependency}}
}

void target() {
  V indices{0, 1}, values{10, 20};
  auto view = std::views::transform(indices, [&](int n) -> int& { return values[n]; });
  auto i = view.begin();
  int& x = *i;
  values.clear(); // expected-note {{dependency invalidated here}}
  ++i;
  ++x; // expected-error {{use of invalidated dependency}}
}

void parent() {
  V indices{0}, values{10};
  int& x = *std::views::transform(indices, index_into(values)).begin();
  auto i = std::views::transform(indices, index_into(values)).begin(); // expected-note {{dependency invalidated here}}
  ++x;
  ++*i; // expected-error {{use of invalidated dependency}}
}

void fresh() {
  V indices{0}, a{10}, b{20};
  auto va = std::views::transform(indices, index_into(a));
  auto vb = std::views::transform(indices, index_into(b));
  auto i = va.begin();
  int& old = *i;
  a.clear(); // expected-note {{dependency invalidated here}}
  a.push_back(2);
  ++*i;
  ++*vb.begin();
  ++old; // expected-error {{use of invalidated dependency}}
}

using It = decltype(std::views::transform(std::declval<V&>(), index_into(std::declval<V&>())).begin());

void unknown_branch(V& a, V& b, It opaque, bool choose) {
  auto view = std::views::transform(a, index_into(b));
  auto i = view.begin();
  if (choose)
    i = opaque;
  ++*i; // expected-error {{operation requires a checked callable binding}}
}

void known_branch(V& a, V& b, It opaque, bool choose) {
  auto view = std::views::transform(a, index_into(b));
  if (choose)
    opaque = view.begin();
  ++*opaque; // expected-error {{operation requires a checked callable binding}}
}

void identity() {
  V v{10};
  auto view = std::views::transform(v, [](int& n) -> int& { return n; });
  auto& x = *view.begin();
  v.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void unsafe() {
  V v{1};
  auto view = std::views::transform(v, [&](int) { return (v.clear(), 42); });
  (void)*view.begin(); // expected-error {{deferred call must be lifetime-neutral}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
