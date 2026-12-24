// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s

struct [[clang::depends_on(data, parent)]] Cursor {
  [[clang::lifetime_checked(trusted, returns_from(this))]] Cursor& advance();
  [[clang::lifetime_checked(trusted, uses(this.data), returns_from(this.data))]] int& read();
};
struct [[clang::depends_on(data)]] Reader {
  [[clang::lifetime_checked(trusted, returns_from(x))]] Reader(int& x);
  [[clang::lifetime_checked(trusted, returns_from(data = this.data, parent = this))]] Cursor start();
};

struct [[clang::owns(codes, int, disjoint)]] Packet {};
struct [[clang::lifetime_handle]] Query {
  [[clang::lifetime_checked(trusted, yields(this))]] int& get();
};
template<class F>
[[clang::lifetime_checked(trusted, maps(p, f))]] Query lookup(Packet& p, F&& f);

struct [[clang::lifetime_handle]] Token {
  [[clang::lifetime_checked(trusted, returns_from(x))]] Token(int& x);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int& read();
};
struct [[clang::lifetime_handle]] Channel {
  using Argument = Token;
  [[clang::lifetime_checked(trusted, yields(this, Argument))]] Token next();
};
struct Bound {};
struct Bind {
  template<class F> [[clang::lifetime_checked(trusted, partial())]] Bound operator()(F&&) const;
  // connect(t, bind(f)) has the contract of bind(t, f).
  template<class F> [[clang::lifetime_checked(trusted, maps(t, f))]] Channel operator()(Token t, F&& f) const;
};
inline constexpr Bind bind{};
[[clang::lifetime_checked(trusted, compose())]] Channel connect(Token, Bound&&);

namespace [[clang::lifetime_checked]] test {
Channel pipeline(Token t) {
  return connect(t, bind([](Token x) { return x; }));
}
int disconnected() {
  int x = 1;
  auto c = pipeline(Token(x));
  {
    int y = 2;
    c = pipeline(Token(y));
  } // expected-note {{dependency invalidated here}}
  return c.next().read(); // expected-error {{use of invalidated dependency}}
}
int& read_token(int& x) { return pipeline(Token(x)).next().read(); }

struct [[clang::lifetime_region(data)]] Base {
  [[clang::lifetime_checked(trusted)]] virtual void touch() {}
  [[clang::lifetime_checked(trusted)]] virtual void closed() final {}
};
void closed_dispatch(Base& b) {
  b.Base::touch();
  b.closed();
}
void open_dispatch(Base& b) {
  b.touch(); // expected-error {{virtual dispatch has no lifetime contract covering overrides}}
}

void projection(Packet& p, int& external) {
  auto q = lookup(p, [&](int) -> int& { return external; });
  ++q.get();
}
void unknown(Query q) {
  ++q.get(); // expected-error {{operation requires a checked callable binding}}
}
void copy(int& x) {
  Reader a(x);
  auto i = a.start();
  {
    Reader b(x);
    auto j = b.start();
    i = j;
  } // expected-note {{dependency invalidated here}}
  i.advance(); // expected-error {{use of invalidated dependency}}
}
int& read(int& x) {
  auto i = Reader(x).start();
  return i.read();
}
Cursor escape(int& x) {
  Reader r(x);
  return r.start(); // expected-error {{result dependency is not covered}}
}
} // namespace test
