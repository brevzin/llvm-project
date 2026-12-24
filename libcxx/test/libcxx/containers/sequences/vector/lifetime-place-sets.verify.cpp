// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <memory>
#include <span>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__) && !defined(_LIBCPP_ABI_BOUNDED_ITERATORS_IN_VECTOR)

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
  b.clear(); // expected-note {{dependency invalidated here}}
  return *r; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
long stale() {
  V v{1, 2, 3};
  auto i = v.cbegin();
  v.erase(v.begin()); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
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
  append(v); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

struct Element {
  ~Element();
};

template<class T>
struct OtherAllocator : std::allocator<T> {};

// Observing the representation doesn't call the element's destructor.
[[clang::lifetime_checked]]
bool observers(const std::vector<Element>& v) {
  return v.empty() || v.size() == v.capacity();
}

[[clang::destroys(v.elements)]]
void unsupported_element(std::vector<Element>& v) {
  v.clear(); // expected-error {{element destruction is not known to be confined}}
}

[[clang::lifetime_checked]]
void implicit_destruction() {
  std::vector<Element> v; // expected-error {{owner destruction is not known to be confined}}
}

struct Local {
  std::vector<int> payload;
  Local() = default;
  Local(const Local&) = default;
  [[clang::lifetime_checked]] ~Local() { payload.clear(); }
};

[[clang::destroys(v.elements)]]
void checked_destructor(std::vector<Local>& v) { v.clear(); }

// Knowing how to destroy a Local does not tell us how to copy or move one.
[[clang::invalidates(v.elements)]]
void unsupported_copy(std::vector<Local>& v, const Local& x) {
  v.push_back(x); // expected-error {{has no verified lifetime contract}}
}

[[clang::lifetime_checked]]
void nested_local() {
  std::vector<std::vector<int>> rows;
  rows.clear();
}

[[clang::destroys(v.elements)]]
long nested(std::vector<V>& v) {
  auto i = v.front().begin();
  v.clear(); // expected-note {{dependency invalidated here}}
  return *i; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked]]
double non_integral() {
  std::vector<double> v{1.0};
  auto p = v.begin();
  v.push_back(v.front()); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

// The model is opt-in; the same instantiation remains usable in legacy code.
void legacy(std::vector<Element>& v) { v.clear(); }

[[clang::lifetime_checked]]
void unsupported_allocator(std::vector<int, OtherAllocator<int>>& v) {
  v.clear(); // expected-error {{has no verified lifetime contract}}
}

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
  v.clear(); // expected-note {{dependency invalidated here}}
  return x; // expected-error {{use of invalidated dependency}}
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
  a.clear(); // expected-note {{dependency invalidated here}}
  return *old.i; // expected-error {{use of invalidated dependency}}
}

struct Wrapped {
  V data;
  V scratch;
  [[clang::returns_from(this.data.elements)]] long& first() { return data.front(); }
  [[clang::destroys(this.scratch.elements)]] void reset() { scratch.clear(); }
};

long separate_members() {
  Wrapped w{{1}, {2}};
  auto& x = w.first();
  w.reset();
  return x;
}

long implicit_range_body() {
  V v{1};
  long x = 0;
  long* p = &x;
  for (auto n : v)
    [[maybe_unused]] long y = n, *q = (p = &y); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

void bad_loop() {
  V v{1, 2};
  for (long& x : v) { // expected-error {{use of invalidated dependency}}
    if (x == 1)
      v.clear(); // expected-note {{dependency invalidated here}}
  }
}
} // namespace defaults

#else
// expected-no-diagnostics
#endif
