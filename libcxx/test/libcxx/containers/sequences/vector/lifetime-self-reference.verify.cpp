// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using Views = std::vector<std::string_view>;

template<class Storage>
struct Table {
  Storage text;
  Views fields;
};

using Row = Table<std::vector<char>>;
Row parse(std::string_view input) {
  Row t;
  t.text.assign(input.begin(), input.end());
  t.fields.push_back(std::string_view(t.text.data(), t.text.size()));
  return t;
}
Row relay(std::string_view input) { return parse(input); }
char owned() {
  auto t = relay(std::string("red"));
  auto b = std::move(t);
  return b.fields[0][0];
}
char expired_owner() {
  auto t = parse("red");
  t.text.clear(); // expected-note {{dependency invalidated here}}
  return t.fields[0][0]; // expected-error {{use of invalidated dependency}}
}
char expired_temporary() {
  auto word = parse("red").fields[0]; // expected-note {{dependency invalidated here}}
  return word[0]; // expected-error {{use of invalidated dependency}}
}
char immediate() { return parse("red").fields[0][0]; }
Table<std::string> depends_on_nrvo() {
  Table<std::string> a{"abc", {}};
  a.fields.push_back(a.text);
  return a; // expected-error {{stored dependency escapes its source}}
}
Row mixed(std::string_view input) {
  Row t{{'x'}, {}};
  t.fields.push_back(std::string_view(t.text.data(), t.text.size()));
  t.fields.push_back(input);
  return t;
}
char two_sources() {
  auto t = mixed(std::string("external")); // expected-note {{dependency invalidated here}}
  char good = t.fields[0][0];
  return good + t.fields[1][0]; // expected-error {{use of invalidated dependency}}
}
void self_assign() {
  std::vector<char> v{'x'};
  v.assign(v.begin(), v.end()); // expected-error {{cannot prove arguments are disjoint}}
}

char copy() {
  Table<std::vector<char>> a{{'x'}, {}};
  a.fields.push_back(std::string_view(a.text.data(), a.text.size()));
  auto b = a;
  auto& slot = b.fields[0];
  a.fields.clear();
  b.text.clear();
  char good = slot[0];
  a.text.clear(); // expected-note {{dependency invalidated here}}
  return good + slot[0]; // expected-error {{use of invalidated dependency}}
}

char copy_string() {
  Table<std::string> a{"abc", {}};
  a.fields.push_back(a.text);
  a.fields.push_back("external");
  auto b = a;
  a.text.clear(); // expected-note {{dependency invalidated here}}
  char good = b.text[0] + b.fields[1][0];
  return good + b.fields[0][0]; // expected-error {{use of invalidated dependency}}
}

char repair() {
  Table<std::string> a{"abc", {}};
  a.fields.push_back(a.text);
  auto b = a;
  b.fields[0] = b.text;
  a.text.clear();
  return b.fields[0][0];
}

Views clone(const Views& src) { return src; }
Views relay(const Views& src) { return clone(src); }
void assign(Views& dst, const Views& src) { dst = src; }

char ordered_copy() {
  std::string a = "a", b = "b";
  Views src{a, b};
  auto dst = relay(src);
  src.clear();
  b.clear(); // expected-note {{dependency invalidated here}}
  char good = dst[0][0];
  return good + dst[1][0]; // expected-error {{use of invalidated dependency}}
}
char ordered_assignment() {
  std::string a = "a", b = "b", c = "c";
  Views dst{c}, src{a, b};
  assign(dst, src);
  c.clear();
  a.clear(); // expected-note {{dependency invalidated here}}
  char good = dst[1][0];
  return good + dst[0][0]; // expected-error {{use of invalidated dependency}}
}
void empty_copy() {
  Views src;
  auto dst = relay(src);
  std::string text = "one";
  dst.push_back(text);
  assign(dst, src);
  text.clear();
  dst.push_back("x");
  (void)dst.front()[0];
}
Views unsafe_append(const Views& src) {
  auto dst = clone(src);
  std::string local = "local";
  dst.push_back(local);
  return dst; // expected-error {{stored dependency escapes its source}}
}
Views copy_and_clear(Views& src) {
  auto result = src;
  src.clear();
  return result;
}
char snapshot() {
  Views src{"abc"};
  auto dst = copy_and_clear(src);
  return dst[0][0];
}
Views save(const Views& src, std::string& s) {
  auto dst = src;
  s.clear();
  return dst; // expected-note {{dependency must still be valid for this use}}
}
void survival() {
  std::string a = "abc", b = "def";
  Views src{a};
  auto good = save(src, b);
  good.clear();
  (void)save(src, a); // expected-error {{argument may be invalidated before use}}
}
char stale_source() {
  std::string a = "a";
  Views src{a};
  a.clear(); // expected-note {{dependency invalidated here}}
  auto dst = clone(src); // expected-error {{use of invalidated dependency}}
  return dst[0][0];
}

char transfer() {
  Table<std::vector<char>> a{{'x'}, {}};
  a.fields.push_back(std::string_view(a.text.data(), a.text.size()));
  auto& field = a.fields[0];
  auto b = std::move(a);
  auto c = std::move(b);
  a.text.clear();
  b.text.clear();
  return c.fields[0][0] + field[0];
}

char release() {
  Table<std::vector<char>> a{{'x'}, {}};
  a.fields.push_back(std::string_view(a.text.data(), a.text.size()));
  auto b = std::move(a);
  b.text.clear(); // expected-note {{dependency invalidated here}}
  return b.fields[0][0]; // expected-error {{use of invalidated dependency}}
}

char may_be_inline() {
  Table<std::string> a{"abc", {}};
  a.fields.push_back(a.text);
  a.fields.push_back("external");
  auto b = std::move(a); // expected-note {{dependency invalidated here}}
  char ok = b.fields[1][0];
  return ok + b.fields[0][0]; // expected-error {{use of invalidated dependency}}
}

struct Reversed {
  Views fields;
  std::string text;
};
char reversed() {
  Reversed a{{}, "abc"};
  a.fields.push_back(a.text);
  auto b = std::move(a); // expected-note {{dependency invalidated here}}
  return b.fields[0][0]; // expected-error {{use of invalidated dependency}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
