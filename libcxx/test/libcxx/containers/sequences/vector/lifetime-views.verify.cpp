// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using Views = std::vector<std::string_view>;
using Spans = std::vector<std::span<int>>;

char slot_and_target() {
  std::string s = "hello";
  Views views;
  views.push_back(s);
  auto& slot = views[0];
  auto copy = slot;
  auto& c = slot[0];
  views.clear(); // expected-note {{dependency invalidated here}}
  char x = copy[0] + c;
  return slot[0] + x; // expected-error {{use of invalidated dependency}}
}

char first_use_after_clear() {
  std::string s = "hello";
  Views views;
  views.emplace_back(s);
  s.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}

char temporary() {
  Views views;
  views.emplace_back(std::string("hello")); // expected-note {{dependency invalidated here}}
  return views.front()[0]; // expected-error {{use of invalidated dependency}}
}

char expired() {
  Views views;
  {
    std::string s = "hello";
    views.emplace_back(s);
  } // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}

char reuse() {
  Views views;
  {
    std::string s = "old";
    views.push_back(s);
  }
  views.clear();
  views.emplace_back("new");
  return views[0][0];
}

char outlive_container() {
  std::string s = "hello";
  const char* p = s.data();
  {
    Views views;
    views.push_back(s);
    p = views[0].data();
  }
  return *p;
}

void span_reference() {
  std::vector<int> data{1, 2};
  Spans views;
  auto& slot = views.emplace_back(data);
  int& x = slot[0];
  int* p = slot.data();
  views.reserve(32); // expected-note {{dependency invalidated here}}
  ++x;
  ++*p;
  ++views.front()[0];
  ++slot[0]; // expected-error {{use of invalidated dependency}}
}

void span_move() {
  std::vector<int> a{1};
  Spans views;
  views.push_back(a);
  std::vector<int> b(std::move(a));
  a.clear();
  ++views[0][0];
  b.clear(); // expected-note {{dependency invalidated here}}
  ++views[0][0]; // expected-error {{use of invalidated dependency}}
}

char self_append() {
  std::string s = "hello";
  Views views;
  views.push_back(s);
  views.push_back(views[0]);
  return views[1][0];
}

void remember(Views& out, const std::string& s) { out.push_back(s); }
void remember_view(Views& out, std::string_view sv) { out.emplace_back(sv); }
void remember_span(Spans& out, std::vector<int>& src) { out.emplace_back(src); }

char after_call() {
  std::string s = "hello";
  Views views;
  remember(views, s);
  s.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
char temporary_argument() {
  Views views;
  remember(views, std::string("hello")); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
char incoming_view() {
  std::string s = "hello";
  Views views;
  remember_view(views, s);
  s.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
int incoming_span() {
  std::vector<int> src{1};
  Spans spans;
  remember_span(spans, src);
  src.clear(); // expected-note {{dependency invalidated here}}
  return spans.front()[0]; // expected-error {{use of invalidated dependency}}
}
void escape(Views& out) {
  std::string local = "hello";
  remember(out, local);
} // expected-error {{stored dependency escapes its source}}

void replace(Views& out, const std::string& s) {
  out.clear();
  remember(out, s);
}
char replaced() {
  std::string a = "first", b = "second";
  Views views;
  remember(views, a);
  replace(views, b);
  a.clear();
  return views.front()[0];
}
void literal(Views& out) { out.emplace_back("hello"); }
char static_storage() {
  Views views;
  literal(views);
  return views[0][0];
}

char precise() {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  views.push_back(b);
  views.reserve(64);
  a.clear(); // expected-note {{dependency invalidated here}}
  const Views& cv = views;
  char x = views[1][0] + cv.at(1)[0] + cv.back()[0];
  return views[0][0] + x; // expected-error {{use of invalidated dependency}}
}
char other_order() {
  std::string a = "first", b = "second";
  Views views;
  remember(views, a);
  remember(views, b);
  b.clear(); // expected-note {{dependency invalidated here}}
  char x = views.front()[0];
  return views.back()[0] + x; // expected-error {{use of invalidated dependency}}
}
char overwrite() {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  auto copy = views[0];
  views[0] = b;
  char x = copy[0];
  a.clear();
  char y = views[0][0];
  b.clear(); // expected-note {{dependency invalidated here}}
  return x + y + views[0][0]; // expected-error {{use of invalidated dependency}}
}
char repair() {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  a.clear();
  views.front() = b; // replacing the view doesn't read its old target
  return views[0][0];
}
char dynamic_write(unsigned i) {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  views.push_back(a);
  views[i] = b;
  b.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
void maybe_clear(Views& out, bool flag) {
  if (flag)
    out.clear();
}
char shifted(bool flag) {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  maybe_clear(views, flag);
  views.push_back(b);
  b.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
char dynamic(unsigned i) {
  std::string a = "first", b = "second";
  Views views;
  views.push_back(a);
  views.push_back(b);
  a.clear(); // expected-note {{dependency invalidated here}}
  return views[i][0]; // expected-error {{use of invalidated dependency}}
}
void indexed_span() {
  std::vector<int> a{1}, b{2};
  Spans spans;
  spans.emplace_back(a);
  spans.emplace_back(b);
  std::vector<int> c(std::move(a));
  a.clear();
  ++spans[0][0];
  c.clear(); // expected-note {{dependency invalidated here}}
  ++spans[1][0];
  ++spans[0][0]; // expected-error {{use of invalidated dependency}}
}
char loop(int n) {
  std::string a = "first", b = "second";
  Views views;
  for (int i = 0; i < n; ++i)
    views.push_back(a);
  views.push_back(b);
  a.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
