// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <ranges>
#include <string>
#include <string_view>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_STRING_VIEW)
// An unchecked conversion can invalidate storage even when the projection
// body itself is completely harmless.
struct [[clang::lifetime_handle]] Converted {
  template<class T> Converted(T);
};

namespace [[clang::lifetime_checked]] app {
using S = std::string_view;
auto split(S s) { return s | std::views::split(','); }
auto direct(S s) { return std::views::split(s, ','); }

void parent(S s) {
  auto named = split(s);
  auto i = named.begin();
  ++i;
  auto j = direct(s).begin(); // expected-note {{dependency invalidated here}}
  auto token = *j; // The two endpoints already exist in the iterator.
  (void)token;
  ++j; // expected-error {{use of invalidated dependency}}
}

void source() {
  auto p = split(std::string("one,two")); // expected-note {{dependency invalidated here}}
  (void)p.begin(); // expected-error {{use of invalidated dependency}}
}

auto escape() {
  std::string local = "one,two";
  return split(local); // expected-error {{result dependency is not covered}}
}

#if __cplusplus >= 202302L
auto words(S s) {
  return s | std::views::split(',') | std::views::transform([](auto part) { return S(part); });
}
char independent() {
  auto part = *direct("one,two").begin();
  auto first = *words("one,two").begin();
  return S(part)[0] + first[0];
}
char stale() {
  std::string s = "one,two";
  auto w = words(s);
  auto i = w.begin();
  ++i;
  auto token = *i;
  s.clear(); // expected-note {{dependency invalidated here}}
  return token[0]; // expected-error {{use of invalidated dependency}}
}
void conversion(S s) {
  auto p = s | std::views::split(',') | std::views::transform([](Converted) { return S("ok"); });
  (void)*p.begin(); // expected-error {{unsupported handle construction}}
}
char capture(S s, S other) {
  auto p = s | std::views::split(',') | std::views::transform([&](auto) { return other; }); // expected-error {{expected a projection with known reference captures}}
  return (*p.begin())[0];
}
#endif
} // namespace app
#else
// expected-no-diagnostics
#endif
