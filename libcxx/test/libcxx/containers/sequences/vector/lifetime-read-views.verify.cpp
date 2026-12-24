// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <string>
#include <string_view>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using Views = std::vector<std::string_view>;

std::string_view first(const Views& v) { return v.front(); }
const std::string_view& first_ref(const Views& v) { return v.front(); }
std::string_view second(const Views& v) { return v[1]; }
std::string_view last(const Views& v) { return v.back(); }
std::string_view relay(const Views& v) { return first(v); }
char initial(const Views& v) { return first_ref(v)[0]; }
const char& character(const Views& v) { return first_ref(v)[0]; }
char at(const Views& v, unsigned i) { return v[i][0]; }

char slot() {
  std::string s = "hello";
  Views v;
  v.push_back(s);
  auto& ref = first_ref(v);
  auto copy = relay(v);
  auto& c   = character(v);
  v.clear(); // expected-note {{dependency invalidated here}}
  char a = copy[0] + c;
  return ref[0] + a; // expected-error {{use of invalidated dependency}}
}
char target() {
  std::string s = "hello";
  Views v;
  v.push_back(s);
  auto copy = first(v);
  s.clear(); // expected-note {{dependency invalidated here}}
  return copy[0]; // expected-error {{use of invalidated dependency}}
}
char read_late() {
  std::string s = "hello";
  Views v;
  v.push_back(s);
  s.clear(); // expected-note {{dependency invalidated here}}
  return initial(v); // expected-error {{use of invalidated dependency}}
}
char precise() {
  std::string a = "one", b = "two";
  Views v;
  v.push_back(a);
  v.push_back(b);
  a.clear(); // expected-note {{dependency invalidated here}}
  char c = second(v)[0] + last(v)[0];
  return relay(v)[0] + c; // expected-error {{use of invalidated dependency}}
}
char dynamic(unsigned i) {
  std::string a = "one", b = "two";
  Views v;
  v.push_back(a);
  v.push_back(b);
  a.clear(); // expected-note {{dependency invalidated here}}
  return at(v, i); // expected-error {{use of invalidated dependency}}
}
char after(const Views& v, std::string& s) {
  s.clear();
  return initial(v); // expected-note {{dependency must still be valid for this use}}
}
char invalidated_before_read() {
  std::string s = "hello", t = "other";
  Views v;
  v.push_back(s);
  char c = after(v, t);
  return c + after(v, s); // expected-error {{argument may be invalidated before use}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
