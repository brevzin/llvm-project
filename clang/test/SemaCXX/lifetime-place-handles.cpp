// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s

#if !__has_cpp_attribute(clang::lifetime_handle)
#error missing lifetime handle support
#endif

// No library headers. The owner and position have deliberately unfamiliar
// names; all the facts about them must come from contracts.
template<class T>
struct [[clang::lifetime_handle(__is_integral(T))]] Cursor {
  T *p;

  // A reference to a field of the cursor cannot use its pointee's lifetime.
  [[clang::lifetime_checked(trusted, returns_from(this))]]
  int &cursor_field();

  [[clang::lifetime_checked]]
  T &read() const { return *p; }

  [[clang::returns_from(this)]]
  Cursor &step() { ++p; return *this; }

  [[clang::same_sequence(a, b)]]
  friend bool operator==(Cursor a, Cursor b) { return a.p == b.p; }
};

template<class T>
struct [[clang::lifetime_region(tape, __is_integral(T))]] Recorder {
  T *data;

  [[clang::lifetime_checked(trusted)]]
  Recorder() : data(new T[2]{}) {}

  [[clang::lifetime_checked(trusted)]]
  ~Recorder() { delete[] data; }

  [[clang::lifetime_checked(trusted, returns_from(this.tape))]]
  Cursor<T> head() { return {data}; }

  [[clang::lifetime_checked(trusted, same_sequence(pos, this.tape),
                            invalidates(this.tape), returns_from(this.tape))]]
  Cursor<T> replace(Cursor<T> pos);

  void clear() {} // No contract, regardless of its spelling.
};

template<class T>
Cursor<T> Recorder<T>::replace(Cursor<T> old) {
  delete[] data;
  data = new T[2]{};
  return head();
}

using R = Recorder<long>;

// Trusted declarations would conceal all three implementation errors.
struct [[clang::lifetime_handle]] Broken {
  int *p;
  [[clang::returns_from(origin(x))]]
  Broken(int *x, int *y) : p(y) {} // expected-error {{result dependency is not covered}}

  [[clang::returns_from(origin(this))]]
  int &read(int &other) const {
    return other; // expected-error {{result dependency is not covered}}
  }

  [[clang::returns_from(this)]]
  Broken &advance(Broken &other) {
    return other; // expected-error {{expected a reference to *this}}
  }
};

struct [[clang::lifetime_handle]] Ambiguous {
  int *a, *b;
  [[clang::lifetime_checked]] int &read() const {
    return *b; // expected-error {{unsupported MemberExpr}}
  }
};

[[clang::lifetime_checked(invalidates(r.tape), returns_from(r.tape))]]
Cursor<long> reset(R &r) {
  return r.replace(r.head());
}

[[clang::lifetime_checked]]
long fresh() {
  R r;
  auto i = r.head();
  i.step();
  i = reset(r);
  return i.read();
}

[[clang::lifetime_checked]]
long stale_copy() {
  R r;
  auto i = r.head();
  auto old = i;
  i = reset(r); // expected-note {{dependency invalidated here}}
  return old.read(); // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
long stale_reference() {
  R r;
  auto i = r.head();
  auto &x = i.read();
  r.replace(i); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
long slot_reference() {
  R a, b;
  auto i = a.head();
  auto &alias = i.step();
  i = b.head();
  reset(a);
  return alias.read(); // The slot now carries a borrow from b.
}

[[clang::lifetime_checked]]
int wrong_level(Cursor<int> i) {
  return i.cursor_field(); // expected-error {{has no verified lifetime contract}}
}

[[clang::lifetime_checked]]
bool same_owner() {
  R a;
  auto i = a.head();
  return i.step() == a.head();
}

[[clang::lifetime_checked]]
bool different_owners() {
  R a, b;
  return a.head() == b.head(); // expected-error {{cannot prove arguments belong to the same sequence}}
}

[[clang::lifetime_checked]]
void wrong_receiver() {
  R a, b;
  a.replace(b.head()); // expected-error {{cannot prove arguments belong to the same sequence}}
}

[[clang::lifetime_checked]]
void unannotated(R &r) {
  r.clear(); // expected-error {{has no verified lifetime contract}}
}

struct NonIntegral {};
[[clang::lifetime_checked]]
void disabled(Recorder<NonIntegral> &r) {
  r.head(); // expected-error {{has no verified lifetime contract}}
}

[[clang::lifetime_checked]]
long dead_temporary() {
  auto i = R().head(); // expected-note {{dependency invalidated here}}
  return i.read(); // expected-error {{use of invalidated dependency}}
}
