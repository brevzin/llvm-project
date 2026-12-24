// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <memory>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)

struct Item {
  int n;
  [[clang::lifetime_checked]] explicit Item(int x) : n(x) {}
  [[clang::lifetime_checked]] Item(const Item& x) : n(x.n) {}
  [[clang::lifetime_checked]] Item(Item&& x) noexcept : n(x.n) {}
  [[clang::lifetime_checked]] ~Item() {}
};

struct CopyFallback {
  [[clang::lifetime_checked]] explicit CopyFallback(int) {}
  [[clang::lifetime_checked]] CopyFallback(const CopyFallback&) {}
  CopyFallback(CopyFallback&&) noexcept(false) {}
};

struct UncheckedMove {
  [[clang::lifetime_checked]] explicit UncheckedMove(int) {}
  [[clang::lifetime_checked]] UncheckedMove(const UncheckedMove&) {}
  UncheckedMove(UncheckedMove&&) noexcept {}
};

struct Overloaded {
  [[clang::lifetime_checked]] explicit Overloaded(int) {}
  [[clang::lifetime_checked]] Overloaded(const Overloaded&) {}
  Overloaded(Overloaded&) {}
};

struct Link {
  int n;
  int& previous;
  Link(int& x) : n(0), previous(x) {}
};

struct Reset {
  [[clang::destroys(v.elements)]] explicit Reset(std::vector<int>& v) { v.clear(); }
};

template <class T>
struct CustomAllocator : std::allocator<T> {};

namespace [[clang::lifetime_checked]] app {
void scalar() {
  std::vector<int> v{1};
  v.push_back(v[0]);
  auto& x = v.emplace_back(v[0]);
  ++x;
}

void element() {
  std::vector<Item> v;
  v.emplace_back(1);
  v.push_back(v[0]);
  auto& old   = v[0];
  auto& fresh = v.emplace_back(old); // expected-note {{dependency invalidated here}}
  ++fresh.n;
  ++old.n; // expected-error {{use of invalidated dependency}}
}

void move_temporary() {
  std::vector<Item> v;
  v.push_back(Item(1));
  ++v.front().n;
}

template <class T, class... Args>
[[clang::lifetime_checked(effects_of)]]
T& append(std::vector<T>& v, Args&&... args) {
  return v.emplace_back(std::forward<Args>(args)...);
}

void forward_pack() {
  std::vector<Item> v;
  auto& old   = append(v, 42);
  auto& fresh = append(v, old); // expected-note {{dependency invalidated here}}
  ++fresh.n;
  ++old.n; // expected-error {{use of invalidated dependency}}
}

void copy_fallback() {
  std::vector<CopyFallback> v;
#if _LIBCPP_HAS_EXCEPTIONS
  v.emplace_back(1); // move_if_noexcept selects the checked copy
  v.push_back(v.front());
#else
  v.emplace_back(1); // expected-error {{call to 'CopyFallback' has no verified lifetime contract}}
                     // expected-note@-1 {{while checking relocation from 'CopyFallback &&'}}
#endif
}

void unchecked_push() {
  std::vector<CopyFallback> v;
  // The new element is always constructed from an rvalue, independently of
  // whether moving the old ones would fall back to copying.
  v.push_back(CopyFallback(1)); // expected-error {{call to 'CopyFallback' has no verified lifetime contract}}
}

void unchecked_move() {
  std::vector<UncheckedMove> v;
  // Construction from int is checked. Moving the old elements is not.
  v.emplace_back(1); // expected-error {{call to 'UncheckedMove' has no verified lifetime contract}}
                     // expected-note@-1 {{while checking relocation from 'UncheckedMove &&'}}
}

void forwarding() {
  std::vector<Overloaded> v;
  v.emplace_back(1);
  v.push_back(v[0]);    // passes const Overloaded&
  v.emplace_back(v[0]); // expected-error {{call to 'Overloaded' has no verified lifetime contract}}
}

void other_effect() {
  std::vector<int> source{1};
  int& old = source[0];
  std::vector<Reset> v;
  append(v, source); // expected-note {{dependency invalidated here}}
  ++old; // expected-error {{use of invalidated dependency}}
}

[[clang::invalidates(v.elements)]]
void retains_reference(std::vector<Link>& v, int& x) {
  v.emplace_back(x); // expected-error {{call to 'emplace_back' has no verified lifetime contract}}
}

void unsupported_allocator(std::vector<int, CustomAllocator<int>>& v) {
  v.emplace_back(42); // expected-error {{has no verified lifetime contract}}
}

void unsupported_allocator_push(std::vector<int, CustomAllocator<int>>& v) {
  v.push_back(42); // expected-error {{has no verified lifetime contract}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
