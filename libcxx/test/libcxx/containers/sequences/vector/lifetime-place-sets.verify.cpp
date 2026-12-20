// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <memory>
#include <span>
#include <vector>

#if __has_cpp_attribute(_Clang::__lifetime_handle__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)

using V = std::vector<long>;

[[clang::lifetime_checked]]
long refresh() {
  V v{1, 2, 3};
  auto i = v.begin();
  ++i;
  i = v.erase(i);
  return *i;
}

[[clang::lifetime_checked]]
long behind_increment() {
  V a{1, 2}, b{3};
  auto i  = a.begin();
  auto& r = ++i;
  i       = b.begin();
  b.clear(); // expected-note {{borrow invalidated here}}
  return *r; // expected-error {{use of invalidated borrow}}
}

[[clang::lifetime_checked]]
long stale() {
  V v{1, 2, 3};
  auto i = v.cbegin();
  v.erase(v.begin()); // expected-note {{borrow invalidated here}}
  return *i; // expected-error {{use of invalidated borrow}}
}

[[clang::lifetime_checked]]
void mismatched() {
  V a{1}, b{2};
  a.erase(b.begin()); // expected-error {{cannot prove arguments belong to the same sequence}}
}

[[clang::lifetime_checked(invalidates(v.elements))]]
void append(V& v) {
  v.push_back(v.front());
}

[[clang::lifetime_checked]]
long raw_borrow() {
  V v{1};
  auto p = v.data();
  append(v); // expected-note {{borrow invalidated here}}
  return *p; // expected-error {{use of invalidated borrow}}
}

struct Element {
  ~Element();
};

template<class T>
struct OtherAllocator : std::allocator<T> {};

[[clang::lifetime_checked]]
void unsupported_element(std::vector<Element>& v) {
  v.clear(); // expected-error {{has no verified lifetime contract}}
}

[[clang::lifetime_checked]]
void unsupported_allocator(std::vector<int, OtherAllocator<int>>& v) {
  v.clear(); // expected-error {{has no verified lifetime contract}}
}

#  if __has_cpp_attribute(clang::returns_from)
namespace [[clang::lifetime_checked]] defaults {
long& get(V& v, unsigned n) { return v[n]; }
long& front(std::span<long> s) { return s.front(); }
long* data(std::span<long> s) { return s.data(); }

long post_increment(V& v) {
  auto i   = v.begin();
  auto old = i++;
  return *old;
}

bool mixed(V& v) { return v.begin() == v.cend(); }

void double_all(V& v) {
  for (long& x : v)
    x *= 2;
}

long bad() {
  V v{1, 2};
  auto& x = get(v, 1);
  double_all(v);
  v.clear(); // expected-note {{borrow invalidated here}}
  return x; // expected-error {{use of invalidated borrow}}
}

struct Cursors {
  V::iterator i;
  V::iterator j;
};

long independent_fields() {
  V a{1}, b{2};
  Cursors c{a.begin(), b.begin()};
  a.clear();
  return *c.j;
}

long copied_field() {
  V a{1}, b{2};
  Cursors c{a.begin(), b.begin()};
  auto old = c;
  c.i      = b.begin();
  a.clear(); // expected-note {{borrow invalidated here}}
  return *old.i; // expected-error {{use of invalidated borrow}}
}

void bad_loop() {
  V v{1, 2};
  for (long& x : v) { // expected-error {{use of invalidated borrow}}
    if (x == 1)
      v.clear(); // expected-note {{borrow invalidated here}}
  }
}
} // namespace defaults
#  endif

#else
// expected-no-diagnostics
#endif
