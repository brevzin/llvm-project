// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(data, int, disjoint)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.data))]] int *start();
  [[clang::lifetime_checked(trusted, returns_from(this.data))]] int *finish();
  [[clang::lifetime_checked(trusted, invalidates(this.data))]] void add(const int &x);
};

struct [[clang::lifetime_handle]] Sink {
  Buffer *p;
  [[clang::lifetime_checked(trusted, returns_from(b))]] Sink(Buffer &b);
  [[clang::lifetime_checked(returns_from(this))]] Sink &operator*() { return *this; }
  [[clang::lifetime_checked(effects_of)]] Sink &operator=(const int &x) {
    p->add(x);
    return *this;
  }
};

// The assignment, not scatter, determines the output effect.
[[clang::lifetime_checked(trusted, same_sequence(i, end), writes(s, i), returns_from(origin(s)))]]
Sink scatter(Sink s, int *i, int *end);

namespace [[clang::lifetime_checked]] app {
void append(Buffer &src, Buffer &dst) { // inspect-remark {{invalidates(dst.data), survives(src.data, invalidates(dst.data))}}
  scatter(Sink(dst), src.start(), src.finish()); // expected-note {{dependency must still be valid for this use}}
}
void overlap() {
  Buffer src, dst;
  append(src, dst);
  append(src, src); // expected-error {{argument may be invalidated before use}}
}
void output_origin() {
  Buffer src, dst;
  auto out = scatter(Sink(dst), src.start(), src.finish());
  auto p = dst.start();
  *out = 42; // expected-note {{dependency invalidated here}}
  ++*p; // expected-error {{use of invalidated dependency}}
}
} // namespace app
