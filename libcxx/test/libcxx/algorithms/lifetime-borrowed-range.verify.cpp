// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17
// ADDITIONAL_COMPILE_FLAGS: -Wno-dangling-gsl

#include <algorithm>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS) &&                                \
    !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_STRING)
namespace [[clang::lifetime_checked]] app {
using V    = std::vector<int>;
using View = std::span<const int>;

void temporary_owner() {
  auto d = std::ranges::find(V{1, 2}, 2);
  static_assert(std::same_as<decltype(d), std::ranges::dangling>);
}
int temporary_view() {
  V v{1, 2};
  auto i = std::ranges::find(View{v}, 2);
  return *i;
}
int temporary_backing() {
  auto i = std::ranges::find(View{V{1, 2}}, 2); // expected-note {{dependency invalidated here}}
  static_assert(std::same_as<decltype(i), View::iterator>);
  return *i; // expected-error {{use of invalidated dependency}}
}
int immediate() { return *std::ranges::find(View{V{1, 2}}, 2); }
int begin_temporary() {
  auto i = std::ranges::begin(View{V{1, 2}}); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int mismatched() {
  V a{1}, b{2};
  return *std::ranges::find(a.begin(), b.end(), 2); // expected-error {{cannot prove arguments belong to the same sequence}}
}
auto lookup(View view) { return std::ranges::find(view, 2); }
int expired() {
  V v{1, 2};
  auto i = lookup(v);
  v.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int all_view() {
  V v{1, 2};
  auto all = std::views::all(View{v});
  auto i = std::ranges::find(all, 2);
  v.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int ref_view() {
  V v{1, 2};
  auto i = std::ranges::find(std::views::all(v), 2);
  if (i == v.end())
    return 0;
  v.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int ref_view_reuse() {
  V v{1, 2};
  auto all = std::views::all(v);
  v.clear(); // the ref_view refers to v, not to its old allocation
  v.push_back(3);
  return *std::ranges::find(all, 3);
}
char literal() {
  auto i = std::ranges::find(std::string_view{"abc"}, 'b');
  return *i;
}
char temporary_string() {
  auto i = std::ranges::find(std::string_view{std::string("abc")}, 'b'); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int predicate() {
  V v{1, 2};
  auto i = std::ranges::find_if(v, [](int n) { return n == 2; });
  v.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}
int reentrant() {
  V v{1, 2};
  return *std::ranges::find_if(v, [&](int x) { // expected-error {{callback may invalidate a dependency used after invocation}}
    v.clear();
    return x == 2;
  });
}
// expected-note@* {{dependency must survive the callback for this use}}
} // namespace app
#else
// expected-no-diagnostics
#endif
