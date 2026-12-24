// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)
namespace [[clang::lifetime_checked]] app {
using V = std::vector<int>;
using Strings = std::vector<std::string>;
using Views = std::vector<std::string_view>;

void independent() {
  V a{1}, b{2};
  auto out = std::copy(a.begin(), a.end(), std::back_inserter(b));
  a.clear();
  *out = 3;
  ++out;
}

void direct() {
  V v{1};
  auto out = std::back_inserter(v);
  auto& old = v.front();
  *out = old; // expected-note {{dependency invalidated here}}
  ++old; // expected-error {{use of invalidated dependency}}
}

void self() {
  V v{1};
  std::copy(v.begin(), v.end(), std::back_inserter(v)); // expected-error {{output assignment may invalidate the input sequence}}
}

void append(const V& src, V& dst) {
  std::copy(src.begin(), src.end(), std::back_inserter(dst)); // expected-note {{dependency must still be valid for this use}}
}
void indirect() {
  V a{1}, b{2};
  append(a, b);
  append(a, a); // expected-error {{argument may be invalidated before use}}
}
int old_destination() {
  V a{1}, b{2};
  auto& old = b[0];
  append(a, b); // expected-note {{dependency invalidated here}}
  return old; // expected-error {{use of invalidated dependency}}
}

void collect(const Strings& src, Views& dst) {
  std::copy(src.begin(), src.end(), std::back_inserter(dst));
}
char milestone() {
  Strings strings;
  strings.emplace_back("hello");
  Views views;
  std::copy(strings.begin(), strings.end(), std::back_inserter(views));
  strings.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
char source_scope() {
  Views views;
  {
    Strings strings;
    strings.emplace_back("hello");
    collect(strings, views);
  } // expected-note {{dependency invalidated here}}
  return views.front()[0]; // expected-error {{use of invalidated dependency}}
}
char relocate_source() {
  Strings strings;
  strings.emplace_back("hello");
  Views views;
  collect(strings, views);
  strings.reserve(32); // expected-note {{dependency invalidated here}}
  return views.front()[0]; // expected-error {{use of invalidated dependency}}
}
char transfer_source() {
  Strings strings;
  strings.emplace_back("hello");
  Views views;
  collect(strings, views);
  Strings owner(std::move(strings));
  strings.clear();
  auto& c = views.front()[0];
  views.clear();
  return c; // owner, not views, keeps this character alive
}
void escape(Views& views) {
  Strings strings;
  strings.emplace_back("hello");
  collect(strings, views);
} // expected-error {{stored dependency escapes its source}}
} // namespace app
#else
// expected-no-diagnostics
#endif
