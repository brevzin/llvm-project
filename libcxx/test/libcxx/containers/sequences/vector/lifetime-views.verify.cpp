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
  views.clear(); // expected-note {{borrow invalidated here}}
  char x = copy[0] + c;
  return slot[0] + x; // expected-error {{use of invalidated borrow}}
}

char first_use_after_clear() {
  std::string s = "hello";
  Views views;
  views.emplace_back(s);
  s.clear(); // expected-note {{borrow invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated borrow}}
}

char temporary() {
  Views views;
  views.emplace_back(std::string("hello")); // expected-note {{borrow invalidated here}}
  return views.front()[0]; // expected-error {{use of invalidated borrow}}
}

char expired() {
  Views views;
  {
    std::string s = "hello";
    views.emplace_back(s);
  } // expected-note {{borrow invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated borrow}}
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
  views.reserve(32); // expected-note {{borrow invalidated here}}
  ++x;
  ++*p;
  ++views.front()[0];
  ++slot[0]; // expected-error {{use of invalidated borrow}}
}

void span_move() {
  std::vector<int> a{1};
  Spans views;
  views.push_back(a);
  std::vector<int> b(std::move(a));
  a.clear();
  ++views[0][0];
  b.clear(); // expected-note {{borrow invalidated here}}
  ++views[0][0]; // expected-error {{use of invalidated borrow}}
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
  s.clear(); // expected-note {{borrow invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated borrow}}
}
char temporary_argument() {
  Views views;
  remember(views, std::string("hello")); // expected-note {{borrow invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated borrow}}
}
char incoming_view() {
  std::string s = "hello";
  Views views;
  remember_view(views, s);
  s.clear(); // expected-note {{borrow invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated borrow}}
}
int incoming_span() {
  std::vector<int> src{1};
  Spans spans;
  remember_span(spans, src);
  src.clear(); // expected-note {{borrow invalidated here}}
  return spans.front()[0]; // expected-error {{use of invalidated borrow}}
}
void escape(Views& out) {
  std::string local = "hello";
  remember(out, local);
} // expected-error {{stored borrow escapes its source}}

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
} // namespace app
#else
// expected-no-diagnostics
#endif
