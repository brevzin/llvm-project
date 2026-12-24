// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify=common,scope %s
// RUN: %clang -std=c++26 -flifetime-checking -fsyntax-only -Xclang -verify=common,flag %s
// RUN: %clang -std=c++26 -flifetime-checking -fno-lifetime-checking -fsyntax-only -Xclang -verify=common,scope %s

#if !__has_cpp_attribute(clang::returns_from)
#error no place-set clauses
#endif

int const& outside(int const& x) { return x; }

namespace [[clang::lifetime_checked]] checked {
int const& larger(int const& x, int const& y) { return x < y ? y : x; }
[[clang::lifetime_checked]] int const& first(int const& x, int const&) { return x; }
int const& precise(int const& x, int const&) { return x; }

int dangling() {
  int x = 42;
  auto& y = larger(x, 0); // common-note {{dependency invalidated here}}
  return y; // common-error {{use of invalidated dependency}}
}

int conservative() {
  int x = 42;
  auto& y = first(x, 0); // common-note {{dependency invalidated here}}
  return y; // common-error {{use of invalidated dependency}}
}

int ok() {
  int x = 42;
  auto& y = precise(x, 0);
  return y;
}

int const& compatible(int const& x, long const&, int) { return x; }
int unrelated() {
  int x = 1;
  auto& y = compatible(x, 2L, 3);
  return y;
}

[[clang::returns_from(x)]]
int& lie(int& x, int& y) { return y; } // common-error {{result dependency is not covered}}

struct [[clang::lifetime_region(items)]] Buffer {
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] int& get();
  [[clang::lifetime_checked(trusted, invalidates(this.items))]] void clear();
};

int& get(Buffer& v, int) { return v.get(); }
[[clang::lifetime_checked]] void undeclared_effect(Buffer& v) {
  v.clear(); // common-error {{invalidation is not covered}}
}

[[clang::disjoint(x, v.items), clang::invalidates(v.items)]]
int after(Buffer& v, int& x) { v.clear(); return x; }

void overlap() {
  Buffer v;
  after(v, get(v, 0)); // common-error {{cannot prove arguments are disjoint}}
}

struct Box {
  int x;
  int& value() { return x; }
};
int receiver() {
  int n = 0;
  int *p = &n;
  {
    Box box{1};
    p = &box.value();
  } // common-note {{dependency invalidated here}}
  return *p; // common-error {{use of invalidated dependency}}
}

namespace nested {
int crossing(int& x) {
  return outside(x); // scope-error {{has no verified lifetime contract}}
}
}

void opaque();
void unknown() {
  opaque(); // common-error {{has no verified lifetime contract}}
}
}

void global(checked::Buffer& v) {
  v.clear(); // inferred when checking is enabled
}
void flag_control() {
  checked::Buffer v;
  int& x = v.get();
  global(v); // flag-note {{dependency invalidated here}}
  ++x; // flag-error {{use of invalidated dependency}}
}

struct [[clang::lifetime_checked]] Group {
  [[clang::lifetime_checked]] static void bad(checked::Buffer& v) {
    v.clear(); // common-error {{invalidation is not covered}}
  }
};

[[clang::returns_from(x)]]
int& explicitly_wrong(int& x, int& y) { return y; } // common-error {{result dependency is not covered}}
