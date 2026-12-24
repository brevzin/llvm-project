// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

// Copying a const vector reads its elements through a pointer to mutable T.
// An initializer list always has const elements. The copy contracts therefore
// reject an element type which, like this one, tells the two apart.
#include <cassert>
#include <ranges>
#include <vector>

#include "test_iterators.h"

struct Element {
  enum Operation { initial, from_const, from_mutable, from_rvalue, assign_const, assign_mutable } op;
  Element() : op(initial) {}
  Element(const Element&) : op(from_const) {}
  Element(Element&) : op(from_mutable) {}
  Element(Element&&) noexcept : op(from_rvalue) { ++moves; }
  Element& operator=(const Element&) { op = assign_const; return *this; }
  Element& operator=(Element&) { op = assign_mutable; return *this; }
  static inline int moves = 0;
};

#if TEST_STD_VER >= 23
// copies(this.elements, range) constructs from exactly what the iterator yields. With a known
// size nothing is relocated. The input-only path has no contract because it is.
void from_range() {
  std::vector<Element> src(3);
  const auto& constant = src;
  std::vector<Element> a(std::from_range, src), b(std::from_range, constant);
  std::vector<Element> c(std::from_range, std::move(src));
  assert(a[2].op == Element::from_mutable && b[2].op == Element::from_const);
  assert(c[2].op == Element::from_mutable && Element::moves == 0);

  std::vector<Element> d(std::from_range, src | std::views::transform([](Element&) { return Element(); }));
  assert(d[2].op == Element::from_rvalue && Element::moves == 3);

  using I = cpp20_input_iterator<Element*>;
  std::ranges::subrange input(I(src.data()), sentinel_wrapper<I>(I(src.data() + 3)));
  Element::moves = 0;
  std::vector<Element> e(std::from_range, input);
  assert(e.size() == 3 && Element::moves > 0);
}
#endif

int main(int, char**) {
  const std::vector<Element> src{Element(), Element()};
  assert(src[0].op == Element::from_const);
  std::vector<Element> fresh;
  fresh = src;
  assert(fresh[0].op == Element::from_mutable);
  auto dst = src;
  assert(dst[0].op == Element::from_mutable);
  dst.pop_back();
  dst = src;
  assert(dst[0].op == Element::assign_mutable);
  assert(dst[1].op == Element::from_mutable);
  dst.pop_back();
  dst = {Element(), Element()};
  assert(dst[0].op == Element::assign_const);
  assert(dst[1].op == Element::from_const);
#if TEST_STD_VER >= 23
  from_range();
#endif
  return 0;
}
