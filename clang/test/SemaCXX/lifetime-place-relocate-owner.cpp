// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

struct [[clang::owns(items, int, disjoint)]] Row {
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] Row(Row &&src);
  [[clang::lifetime_checked(trusted)]] Row(const Row &src);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int &front();
};

// Only one of these constructors hands over the old allocation. Both can
// produce an equivalent Row and both operate on separately allocated storage.
template <class T> struct [[clang::owns(rows, T, disjoint)]] Table {
  template <class U> using Move = U &&;
  template <class U> using Copy = const U &;
  [[clang::lifetime_checked(trusted, returns_from(this.rows))]] T &row();
  [[clang::lifetime_checked(trusted, relocates(this.rows, Move))]] void move_rows();
  [[clang::lifetime_checked(trusted, relocates(this.rows, Copy))]] void copy_rows();
  [[clang::lifetime_checked(trusted, destroys(this.rows))]] void clear();
};

struct Child { Row backup; };
struct [[clang::owns(items, int, disjoint)]] Partial {
  Child child;
  [[clang::lifetime_checked(trusted, transfers(src.items, this.items))]] Partial(Partial &&src);
};

namespace [[clang::lifetime_checked]] app {
void not_all_transferred() {
  Table<Partial> t;
  int &x = t.row().child.backup.front();
  t.move_rows(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void move() {
  Table<Row> t;
  Row &r = t.row();
  int &x = r.front();
  t.move_rows(); // expected-note {{dependency invalidated here}}
  ++x;
  r.front(); // expected-error {{use of invalidated dependency}}
}
void copy() {
  Table<Row> t;
  int &x = t.row().front();
  t.copy_rows(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void destroy() {
  Table<Row> t;
  int &x = t.row().front();
  t.move_rows();
  t.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace app
