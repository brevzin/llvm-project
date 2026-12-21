// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14

#include <cassert>
#include <cstddef>
#include <vector>

// Check the actual calls in the relocation loop, independently of the
// compiler's model of them in lifetime-append.verify.cpp.
template <bool NoThrow>
struct Item {
  static inline std::size_t copies, moves;
  int n;
  explicit Item(int x) : n(x) {}
  Item(const Item& x) : n(x.n) { ++copies; }
  Item(Item&& x) noexcept(NoThrow) : n(x.n) {
    ++moves;
    x.n = -1;
  }
};

template <bool NoThrow>
void test() {
  using T = Item<NoThrow>;
  std::vector<T> v;
  v.emplace_back(42);
  while (v.size() < v.capacity())
    v.emplace_back(5);
  const auto n = v.size();
  T::copies = T::moves = 0;
  v.push_back(v[0]);
  assert(v[0].n == 42 && v.back().n == 42);
  // One copy inserts the new element. Relocation accounts for the other n.
  constexpr bool move = NoThrow || !_LIBCPP_HAS_EXCEPTIONS;
  assert(T::moves == (move ? n : 0));
  assert(T::copies == (move ? 1 : n + 1));
}

int main(int, char**) {
  test<true>();
  test<false>();
  return 0;
}
