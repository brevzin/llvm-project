// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(items, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};
struct [[clang::lifetime_handle]] Window {
  int *p;
  [[clang::lifetime_checked(trusted, returns_from(b.items))]] Window(const Buffer &b);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int *begin() const;
};
struct Start {
  template <class R> [[clang::lifetime_checked(infer)]]
  auto operator()(R &&r) const { return r.begin(); }
};
inline constexpr Start start{};

namespace [[clang::lifetime_checked]] app {
int *lookup(Window view) { return start(view); } // inspect-remark {{returns_from(origin(view))}}
int live() {
  Buffer b;
  auto p = start(Window{b});
  return *p;
}
int stale() {
  Buffer b;
  auto p = lookup(b);
  b.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}
int temporary() {
  auto p = start(Window{Buffer{}}); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}
int break_edge(bool cond) {
  int outer = 0;
  int *p = &outer;
  while (cond) {
    int inner = 1;
    p = &inner;
    break; // expected-note {{dependency invalidated here}}
  }
  return *p; // expected-error {{use of invalidated dependency}}
}
int kill_before_break(bool cond) {
  Buffer b;
  int *p = lookup(b);
  while (cond) {
    b.clear(); // expected-note {{dependency invalidated here}}
    if (cond) break;
    p = lookup(b);
  }
  return *p; // expected-error {{use of invalidated dependency}}
}
} // namespace app
