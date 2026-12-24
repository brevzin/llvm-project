// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::lifetime_region(items)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *start();
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int *finish();
  [[clang::lifetime_checked(trusted, invalidates(this.items))]] void clear();
};

namespace [[clang::lifetime_checked]] app {
[[clang::lifetime_checked(rebinds(out, origin(src)))]]
void redirect(int *&out, int *src) { out = src; }

[[clang::lifetime_checked(rebinds(out, origin(src)))]]
void maybe(int *&out, int *src, bool c) {
  if (c) out = src;
} // expected-error {{writeback does not establish the declared origin}}

[[clang::lifetime_checked(rebinds(out, origin(src)))]]
void early(int *&out, int *src, bool c) {
  if (c) return; // expected-error {{writeback does not establish the declared origin}}
  redirect(out, src);
}

int successful_write() {
  Buffer a, b;
  auto p = a.start();
  redirect(p, b.start());
  a.clear();
  return *p;
}

int stale() {
  Buffer a, b;
  auto p = a.start();
  redirect(p, b.start());
  b.clear(); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

template<class I, class F>
[[clang::same_sequence(i, end), clang::lifetime_checked(invokes(f, origin(i)))]]
void each(I i, I end, F f) {
  for (; i != end; ++i) f(*i);
}

void unrelated() {
  Buffer a, b;
  each(a.start(), a.finish(), [&](int) { b.clear(); });
}

void conflict() {
  Buffer a;
  each(a.start(), a.finish(), [&](int) { // expected-error {{callback may invalidate the protected sequence}}
    a.clear(); // expected-note {{dependency invalidated here}}
  });
}

int propagated() {
  Buffer a, b;
  auto j = b.start();
  each(a.start(), a.finish(), [&](int) { b.clear(); }); // expected-note {{dependency invalidated here}}
  return *j; // expected-error {{use of invalidated dependency}}
}

template<class F>
[[clang::lifetime_checked(invokes(f, origin(p)))]]
void unjustified(int *p, int *q, F f) {
  f(*p); // expected-note {{dependency invalidated here}}
  *q = 1; // expected-error {{use of invalidated dependency}}
}

[[clang::invalidates(v.items)]]
bool discard(Buffer &v) {
  v.clear();
  return true;
}

int short_circuit(bool b) {
  Buffer v;
  auto p = v.start();
  if (b && discard(v)) {} // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

void instantiate() {
  Buffer a, b;
  // The body must be valid for *every* callback meeting its contract,
  // even if the particular lambda used here does nothing.
  unjustified(a.start(), b.start(), [](int) {});
}
}
