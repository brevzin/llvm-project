// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <utility>
#include <variant>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Var = std::variant<int, std::vector<int>>;

namespace [[clang::lifetime_checked]] app {
// Peter Dimov's four wrappers. Emplacement can retire either old alternative;
// assignment preserves the active target object, not necessarily its contents.
void f1(Var& v, int& x) {
  v.emplace<0>();
  ++x; // expected-note 2 {{dependency must still be valid for this use}}
}
void f2(Var& v, int& x) {
  v.emplace<1>();
  ++x; // expected-note 2 {{dependency must still be valid for this use}}
}
void f3(Var& v, int& x) {
  v = 5;
  ++x; // expected-note {{dependency must still be valid for this use}}
}
void f4(Var& v, int& x) {
  v = std::vector<int>();
  ++x; // expected-note 2 {{dependency must still be valid for this use}}
}

void independent() {
  Var v;
  int x = 0;
  f1(v, x);
  f2(v, x);
  f3(v, x);
  f4(v, x);
}
void from_int_1() {
  Var v;
  int& x = v.emplace<0>();
  f1(v, x); // expected-error {{argument may be invalidated before use}}
}
void from_int_2() {
  Var v;
  int& x = v.emplace<0>();
  f2(v, x); // expected-error {{argument may be invalidated before use}}
}
void from_int_3() {
  Var v;
  int& x = v.emplace<0>();
  f3(v, x); // assigns 5, then increments the same int
  ++x;
}
void from_int_4() {
  Var v;
  int& x = v.emplace<0>();
  f4(v, x); // expected-error {{argument may be invalidated before use}}
}
void from_vec_1() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f1(v, w[0]); // expected-error {{argument may be invalidated before use}}
}
void from_vec_2() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f2(v, w[0]); // expected-error {{argument may be invalidated before use}}
}
void from_vec_3() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f3(v, w[0]); // expected-error {{argument may be invalidated before use}}
}
void from_vec_4() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  f4(v, w[0]); // expected-error {{argument may be invalidated before use}}
}

void vector_survives() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  int& old = w[0];
  int x = 0;
  f4(v, x); // expected-note {{dependency invalidated here}}
  w.push_back(x);
  ++old; // expected-error {{use of invalidated dependency}}
}
void vector_replaced() {
  Var v;
  auto& w = v.emplace<1>();
  int x = 0;
  f2(v, x); // expected-note {{dependency invalidated here}}
  w.push_back(x); // expected-error {{use of invalidated dependency}}
}
void assign_from_old_element() {
  Var v;
  auto& w = v.emplace<1>(1, 42);
  v = w[0]; // expected-error {{construction argument may be invalidated before use}}
}
void returns_self() {
  Var v;
  auto& n = v.emplace<0>();
  auto& same = (v = 5);
  same.emplace<1>(); // expected-note {{dependency invalidated here}}
  ++n; // expected-error {{use of invalidated dependency}}
}
void assign_copy(Var& v, const std::vector<int>& w) {
  v = w; // expected-error {{has no verified lifetime contract}}
}
void source_loan() {
  Var v;
  std::vector<int> src{1};
  int& x = src[0];
  v = std::move(src); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace app

// A throwing conversion followed by a nonthrowing move may use a temporary.
// Contracts for construction and assignment alone cannot cover that move.
struct ExtraMove {
  [[clang::lifetime_checked]] ExtraMove(int) noexcept(false) {}
  ExtraMove(ExtraMove&&) noexcept {}
  [[clang::lifetime_checked]] void operator=(int) {}
};
[[clang::lifetime_checked]] void unsupported_path(std::variant<double*, ExtraMove>& v) {
  v = 42; // expected-error {{has no verified lifetime contract}}
}
#else
// expected-no-diagnostics
#endif
