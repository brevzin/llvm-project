// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17
// ADDITIONAL_COMPILE_FLAGS: -Wno-return-stack-address

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#if __has_cpp_attribute(_Clang::__owns__)
using Map = std::unordered_map<int, int>;

namespace [[clang::lifetime_checked]] app {
void rehash() {
  Map m{{1, 42}};
  auto it = m.find(1);
  int& x = it->second;
  m.rehash(100); // expected-note {{dependency invalidated here}}
  ++x;
  ++it->second; // expected-error {{use of invalidated dependency 'order'}}
}

void reserve() {
  Map m{{1, 42}};
  auto it = m.begin();
  int& x = (*it).second;
  m.reserve(100); // expected-note {{dependency invalidated here}}
  ++x;
  ++it; // expected-error {{use of invalidated dependency 'order'}}
}

void clear_reference() {
  Map m{{1, 42}};
  int& x = m.find(1)->second;
  m.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

void clear_iterator() {
  Map m{{1, 42}};
  auto it = m.find(1);
  m.clear(); // expected-note {{dependency invalidated here}}
  ++it->second; // expected-error {{use of invalidated dependency 'nodes'}}
}

// The key only has to last for the call.
void temporary_key() {
  Map m{{1, 42}};
  auto it = m.find(int(1));
  {
    int key = 1;
    it = m.find(key);
  }
  int& x = m.at(int(1));
  ++x;
  ++it->second;
}

Map::iterator lookup(Map& m, int key) { return m.find(key); }
int& value(Map::iterator it) { return it->second; }
int& get(Map& m, const int& key) { return m.at(key); }
void grow(Map& m) { m.rehash(100); }
void reset(Map& m) { m.clear(); }

void helpers() {
  Map m{{1, 42}};
  auto it = lookup(m, 1);
  int& x = value(it);
  int& y = get(m, 1);
  grow(m); // expected-note {{dependency invalidated here}}
  ++x;
  ++y;
  value(it); // expected-error {{use of invalidated dependency}}
}
void reset_helper() {
  Map m{{1, 42}};
  int& x = get(m, 1);
  reset(m); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

int sum(const Map& m) {
  int n = 0;
  for (auto& entry : m)
    n += entry.second;
  return n;
}
void rehash_in_loop(Map& m) {
  for (auto& entry : m) { // expected-error {{use of invalidated dependency 'order'}}
    ++entry.second;
    m.rehash(100); // expected-note {{dependency invalidated here}}
  }
}

bool observers(const Map& m, int key) {
  Map::const_iterator it = m.find(key);
  return it != m.cend() && m.contains(key) && m.count(key) && m.size() && !m.empty();
}
bool to_const(Map& m) {
  Map::const_iterator it = m.begin(), last = m.end();
  return it == last;
}
bool different_maps() {
  Map a{{1, 42}}, b{{1, 42}};
  return a.find(1) == b.end(); // expected-error {{cannot prove arguments belong to the same sequence}}
}

Map::iterator escapes() {
  Map m{{1, 42}};
  return m.find(1); // expected-error {{result dependency is not covered}}
}
} // namespace app

// Outside the audited cases the map still works, but isn't checked.
struct Hash {
  std::size_t operator()(int) const;
};
template <class T>
struct Allocator : std::allocator<T> {
  template <class U>
  struct rebind {
    using other = Allocator<U>;
  };
};
using CustomHash = std::unordered_map<int, int, Hash>;
using CustomAllocator =
    std::unordered_map<int, int, std::hash<int>, std::equal_to<int>, Allocator<std::pair<const int, int>>>;
using StringKey = std::unordered_map<std::string, int>;

int unchecked() {
  CustomHash a{{1, 42}};
  CustomAllocator b{{1, 42}};
  StringKey c{{"one", 1}};
  std::pair<const int, int> converted(1, 2.5);
  a.rehash(10);
  b.rehash(10);
  return a.find(1)->second + b.at(1) + c.at("one") + converted.second;
}

namespace [[clang::lifetime_checked]] app {
void custom_hash(CustomHash& m) {
  m.rehash(100); // expected-error {{call to 'rehash' has no verified lifetime contract}}
}
void custom_allocator(CustomAllocator& m) {
  m.clear(); // expected-error {{call to 'clear' has no verified lifetime contract}}
}
void string_key(StringKey& m, const std::string& key) {
  (void)m.find(key); // expected-error {{call to 'find' has no verified lifetime contract}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
