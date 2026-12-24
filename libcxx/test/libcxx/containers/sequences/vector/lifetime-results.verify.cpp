// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17
// ADDITIONAL_COMPILE_FLAGS: -Wno-dangling-gsl

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using Views = std::vector<std::string_view>;
using V = std::vector<int>;

V copy_or_empty(const V& v, bool b) {
  if (b)
    return v;
  else
    return {};
}
V value_or_empty(V v, bool b) {
  if (b)
    return v;
  else
    return {};
}
void consume(V) {}
int passed_by_copy(bool b) {
  V a{42};
  int& x = a[0];
  auto r = value_or_empty(a, b);
  r.clear();
  consume(a);
  return x;
}
int passed_by_move(bool b) {
  V a{42};
  int& x = a[0];
  auto r = value_or_empty(std::move(a), b); // expected-note {{dependency invalidated here}}
  (void)r;
  return x; // expected-error {{use of invalidated dependency}}
}
int cleanup() {
  V a{42};
  int& x = a[0];
  consume(std::move(a)); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}
int temporary() {
  auto r = value_or_empty(V{1, 2}, true);
  return r[0];
}
V identity(V v) { return v; }
V take(V& v) { return std::move(v); }
V relay_owner(V& v) { return identity(std::move(v)); }
V maybe_take(V& v, bool b) {
  if (b)
    return std::move(v);
  return {};
}
int transfer() {
  V a{1};
  int& x = a[0];
  auto b = relay_owner(a);
  a.clear();
  ++x;
  auto c = take(b);
  b.clear();
  ++x;
  c.clear(); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}
int conditional_transfer(bool b) {
  V a{1};
  int& x = a[0];
  auto r = maybe_take(a, b);
  ++x;
  r.clear(); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}
int lose_result() {
  V a{1};
  int& x = a[0];
  (void)identity(std::move(a)); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}
V replace(V v) {
  v.clear();
  v.push_back(42);
  return v;
}
int old_generation() {
  V a{1};
  int& x = a[0];
  auto r = replace(std::move(a)); // expected-note {{dependency invalidated here}}
  return r[0] + x; // expected-error {{use of invalidated dependency}}
}
V explicit_copy(const V& v) { return V(v); }
V nonempty() { return {1, 2, 3}; }
V repeated() { return V(3, 42); }
int independent() {
  V v = nonempty();
  auto a = copy_or_empty(v, true);
  auto b = explicit_copy(v);
  v.clear();
  return a[0] + b[0] + repeated()[0];
}

template <class Part>
std::vector<Part> split(std::string_view input, char delim) {
  std::vector<Part> result;
  while (true) {
    auto pos = input.find(delim);
    result.emplace_back(input.substr(0, pos));
    if (pos == input.npos)
      return result;
    input.remove_prefix(pos + 1);
  }
}
Views relay(std::string_view text) { return split<std::string_view>(text, ','); }

char different_results() {
  std::string s = "red,blue";
  auto a = relay(s);
  auto b = split<std::string>(s, ',');
  s.clear(); // expected-note {{dependency invalidated here}}
  char c = b[0][0];
  return a[1][0] + c; // expected-error {{use of invalidated dependency}}
}
char temporary_input() {
  auto a = relay(std::string("red,blue")); // expected-note {{dependency invalidated here}}
  return a[0][0]; // expected-error {{use of invalidated dependency}}
}
char literal() {
  auto a = relay("red,blue");
  return a[0][0];
}
char copy_from_temporary_result() {
  std::string s = "red,blue";
  auto part = relay(s)[0];
  return part[0];
}
char reference_to_temporary_slot() {
  std::string s = "red,blue";
  auto& part = relay(s)[0]; // expected-note {{dependency invalidated here}}
  return part[0]; // expected-error {{use of invalidated dependency}}
}
char reference_to_temporary_owner() {
  auto& c = split<std::string>("red,blue", ',')[0][0]; // expected-note {{dependency invalidated here}}
  return c; // expected-error {{use of invalidated dependency}}
}
Views escape() {
  std::string local = "red,blue";
  return relay(local); // expected-error {{stored dependency escapes its source}}
}

Views pair(const std::string& a, const std::string& b) {
  Views v;
  v.push_back(a);
  v.push_back(b);
  return v;
}
char moved_slots() {
  std::string a = "one", b = "two";
  auto v = pair(a, b);
  auto& slot = v[1];
  Views other = std::move(v);
  v.clear();
  a.clear();
  char c = slot[0] + other[1][0];
  other.clear(); // expected-note {{dependency invalidated here}}
  return slot[0] + c; // expected-error {{use of invalidated dependency}}
}
char swapped_targets() {
  std::string a = "one", b = "two";
  Views v = relay(a), w = relay(b);
  v.swap(w);
  a.clear(); // expected-note {{dependency invalidated here}}
  char c = v[0][0];
  return w[0][0] + c; // expected-error {{use of invalidated dependency}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
