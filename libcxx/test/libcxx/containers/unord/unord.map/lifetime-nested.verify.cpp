// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Row = std::vector<int>;
using Map = std::unordered_map<int, Row>;

namespace [[clang::lifetime_checked]] app {
// Rehashing only affects the iterator.
void rehash() {
  Map m;
  m[1].push_back(42);
  auto it = m.find(1);
  auto& v = it->second;
  auto& x = v[0];
  m.rehash(100); // expected-note {{dependency invalidated here}}
  ++x;
  v.push_back(1);
  it->second.push_back(1); // expected-error {{use of invalidated dependency 'order'}}
}

// Clearing the vector only affects its elements.
void clear_vector() {
  Map m;
  m[1].push_back(42);
  auto it = m.find(1);
  auto& v = it->second;
  auto& x = v[0];
  v.clear(); // expected-note {{dependency invalidated here}}
  v.push_back(1);
  it->second.push_back(1);
  ++it;
  ++x; // expected-error {{use of invalidated dependency}}
}

// Clearing the map affects all three.
void clear_map_iterator() {
  Map m;
  auto it = m.find(1);
  m.clear(); // expected-note {{dependency invalidated here}}
  it->second.clear(); // expected-error {{use of invalidated dependency 'nodes'}}
}
void clear_map_vector() {
  Map m;
  auto& v = m.at(1);
  m.clear(); // expected-note {{dependency invalidated here}}
  v.clear(); // expected-error {{use of invalidated dependency}}
}
void clear_map_element() {
  Map m;
  auto& x = m.at(1)[0];
  m.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

// The same, through helpers.
Row& row(Map::iterator it) { return it->second; }
int& first(Map& m, int key) { return m.at(key)[0]; }
void add(Map& m, int key, int n) { m[key].push_back(n); }
void grow(Map& m) { m.reserve(100); }
void empty(Row& v) { v.clear(); }
void reset(Map& m) { m.clear(); }

void grow_helper() {
  Map m;
  add(m, 1, 42);
  auto it = m.find(1);
  auto& v = row(it);
  auto& x = first(m, 1);
  grow(m); // expected-note {{dependency invalidated here}}
  ++x;
  empty(v);
  row(it); // expected-error {{use of invalidated dependency}}
}
void empty_helper() {
  Map m;
  add(m, 1, 42);
  auto it = m.find(1);
  auto& x = first(m, 1);
  empty(row(it)); // expected-note {{dependency invalidated here}}
  row(it).push_back(1);
  ++x; // expected-error {{use of invalidated dependency}}
}
// push_back can grow any of the vectors, because keys aren't compared.
void add_helper() {
  Map m;
  add(m, 1, 42);
  auto& v = m.at(1);
  auto& x = first(m, 1);
  add(m, 2, 42); // expected-note {{dependency invalidated here}}
  v.push_back(1);
  ++x; // expected-error {{use of invalidated dependency}}
}
void reset_helper() {
  Map m;
  add(m, 1, 42);
  auto& v = m.at(1);
  reset(m); // expected-note {{dependency invalidated here}}
  empty(v); // expected-error {{use of invalidated dependency}}
}

// A write isn't an invalidation.
void mutate(Map& m) {
  for (auto& entry : m)
    for (int& x : entry.second)
      ++x;
}
void mutation() {
  Map m;
  m[1].push_back(42);
  auto it = m.find(1);
  auto& x = it->second[0];
  mutate(m);
  it->second[0] = 1;
  ++x;
  Row copy = m[1];
  m.clear();
  copy[0] = 1;
}

// A possible insertion might rehash, but doesn't move anything.
void subscript() {
  std::unordered_map<int, int> m;
  auto it = m.find(1);
  int& x = m[1]; // expected-note {{dependency invalidated here}}
  ++x;
  ++it->second; // expected-error {{use of invalidated dependency 'order'}}
}

struct Point {
  int x, y;
};
void record(std::unordered_map<int, Point>& m) {
  int& y = m[1].y;
  ++m[2].x;
  ++y;
}

// Relocating the inner vectors transfers their storage.
void three_levels(std::unordered_map<int, std::vector<Row>>& m) {
  int& x = m[1][0][0];
  m.rehash(100);
  m[1].reserve(100);
  ++x;
  m[1].clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

// Unlike a vector's, a string's characters can be inside the element.
void string_value(std::unordered_map<int, std::string>& m) {
  char& c = m.at(1)[0];
  m.rehash(100);
  ++c;
  m.at(1).clear(); // expected-note {{dependency invalidated here}}
  ++c; // expected-error {{use of invalidated dependency}}
}

// Check the mapped type's constructor, and reject mapped borrows.
struct Unknown {
  Unknown();
};
void unknown_constructor(std::unordered_map<int, Unknown>& m) {
  (void)m[1]; // expected-error {{call to 'Unknown' has no verified lifetime contract}}
}
void borrow(std::unordered_map<int, std::string_view>& m) {
  (void)m[1]; // expected-error {{call to 'operator[]' has no verified lifetime contract}}
}
void nested_borrow(std::unordered_map<int, std::vector<std::string_view>>& m, const std::string& s) {
  m[1].push_back(s); // expected-error {{untracked storage for handles}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
