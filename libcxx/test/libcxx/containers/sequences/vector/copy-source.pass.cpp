// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

// Copying a const vector reads its elements through a pointer to mutable T.
// An initializer list always has const elements. The copy contracts therefore
// reject an element type which, like this one, tells the two apart.
#include <cassert>
#include <vector>

struct Element {
  enum Operation { initial, from_const, from_mutable, assign_const, assign_mutable } op;
  Element() : op(initial) {}
  Element(const Element&) : op(from_const) {}
  Element(Element&) : op(from_mutable) {}
  Element& operator=(const Element&) { op = assign_const; return *this; }
  Element& operator=(Element&) { op = assign_mutable; return *this; }
};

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
  return 0;
}
