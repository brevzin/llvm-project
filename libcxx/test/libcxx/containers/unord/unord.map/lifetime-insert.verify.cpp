// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17
// ADDITIONAL_COMPILE_FLAGS: -Wno-unused-variable

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
using Row = std::vector<int>;
using Map = std::unordered_map<int, Row>;

namespace [[clang::lifetime_checked]] app {
// Inserting doesn't move existing elements, but it might rehash.
void try_emplace() {
  Map m;
  m[1].push_back(42);
  auto it = m.find(1);
  auto& v = m.at(1);
  auto& x = v[0];
  m.try_emplace(2); // expected-note {{dependency invalidated here}}
  ++x;
  v.push_back(1);
  it->second.clear(); // expected-error {{use of invalidated dependency 'order'}}
}

// Assigning replaces the contents of a mapped vector, but not the vector.
void insert_or_assign() {
  Map m;
  m[1].push_back(42);
  auto& v = m.at(1);
  auto& x = v[0];
  m.insert_or_assign(1, Row{}); // expected-note {{dependency invalidated here}}
  v.push_back(1);
  ++x; // expected-error {{use of invalidated dependency}}
}
void insert_or_assign_copy(const Row& row) {
  Map m;
  m[1].push_back(42);
  auto& x = m.at(1)[0];
  m.insert_or_assign(1, row); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void insert_or_assign_iterator() {
  Map m;
  auto it = m.find(1);
  m.insert_or_assign(2, Row{}); // expected-note {{dependency invalidated here}}
  ++it; // expected-error {{use of invalidated dependency 'order'}}
}

// Assigning a scalar only writes to it.
void scalars() {
  std::unordered_map<int, int> m{{1, 42}};
  int& x = m.at(1);
  m.insert_or_assign(1, 5);
  m.try_emplace(2, x);
  ++x;
  m.clear(); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}

// The same, through helpers.
void add(Map& m, int key) { m.try_emplace(key); }
void put(Map& m, int key, const Row& row) { m.insert_or_assign(key, row); }
void helpers() {
  Map m;
  m[1].push_back(42);
  auto& v = m.at(1);
  auto& x = v[0];
  add(m, 2);
  ++x;
  put(m, 1, Row{1}); // expected-note {{dependency invalidated here}}
  v.push_back(1);
  ++x; // expected-error {{use of invalidated dependency}}
}

// If the key exists, try_emplace doesn't run the constructor. Its effects are
// possible, but not guaranteed.
using Views = std::vector<std::string_view>;
struct ClearsViews {
  explicit ClearsViews(Views& v) { v.clear(); }
};
char duplicate_key() {
  Views views;
  std::unordered_map<int, ClearsViews> m;
  m.try_emplace(1, views);
  std::string s = "hello";
  views.push_back(s);
  m.try_emplace(1, views);
  views.push_back("other");
  s.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
template <class M>
void try_put(M& m, Views& views) {
  m.try_emplace(1, views);
}
char duplicate_key_wrapped() {
  Views views;
  std::unordered_map<int, ClearsViews> m;
  std::string s = "hello";
  views.push_back(s);
  try_put(m, views);
  views.push_back("other");
  s.clear(); // expected-note {{dependency invalidated here}}
  return views[0][0]; // expected-error {{use of invalidated dependency}}
}
void new_key() {
  Views views{"hello"};
  std::unordered_map<int, ClearsViews> m;
  auto& view = views[0];
  m.try_emplace(1, views); // expected-note {{dependency invalidated here}}
  (void)view[0]; // expected-error {{use of invalidated dependency}}
}

// insert_or_assign runs exactly one of the two, so rely on what they share.
struct ConstructClears {
  explicit ConstructClears(Views& v) { v.clear(); }
  void operator=(Views&) {}
};
struct AssignClears {
  explicit AssignClears(Views&) {}
  void operator=(Views& v) { v.clear(); }
};
struct BothClear {
  explicit BothClear(Views& v) { v.clear(); }
  void operator=(Views& v) { v.clear(); }
};
template <class T>
char construct_or_assign() {
  Views views;
  std::unordered_map<int, T> m;
  std::string s = "hello";
  views.push_back(s);
  m.insert_or_assign(1, views);
  views.push_back("other");
  s.clear(); // expected-note 2 {{dependency invalidated here}}
  return views[0][0]; // expected-error 2 {{use of invalidated dependency}}
}
template char construct_or_assign<ConstructClears>();
template char construct_or_assign<AssignClears>();
template char construct_or_assign<BothClear>();

// Inputs might alias, which depends on the caller.
void put_before_use(Map& m, int& x) {
  m.insert_or_assign(1, Row{});
  ++x; // expected-note {{dependency must still be valid for this use}}
}
void aliased_inputs() {
  Map a, b;
  a[1].push_back(42);
  put_before_use(b, a.at(1)[0]);
  put_before_use(a, a.at(1)[0]); // expected-error {{argument may be invalidated before use}}
}

// The arguments' own dependencies follow the selected constructor.
void copied_argument() {
  Map m;
  Row row{1, 2};
  int& x = row[0];
  m.try_emplace(1, row);
  m.insert_or_assign(2, row);
  m.insert_or_assign(3, m.at(1));
  ++x;
}
void moved_argument() {
  Map m;
  Row row{1, 2};
  int& x = row[0];
  m.try_emplace(1, std::move(row)); // expected-note {{dependency invalidated here}}
  ++x; // expected-error {{use of invalidated dependency}}
}
void strings(std::unordered_map<int, std::string>& m) {
  char& c = m.at(1)[0];
  m.try_emplace(2, "two");
  ++c;
  m.insert_or_assign(2, std::string("two")); // expected-note {{dependency invalidated here}}
  ++c; // expected-error {{use of invalidated dependency}}
}

// The returned pair has the dependencies of its iterator.
void result() {
  Map m;
  m.try_emplace(1).first->second.push_back(42);
  auto it = m.insert_or_assign(2, Row{}).first;
  it->second.push_back(1);
  auto r = m.try_emplace(3, 2, 7);
  if (r.second)
    r.first->second.push_back(1);
  Row& row = r.first->second;
  m.rehash(100); // expected-note {{dependency invalidated here}}
  if (r.second)
    row.push_back(2);
  r.first->second.push_back(3); // expected-error {{use of invalidated dependency 'order'}}
}
void repeated_result(Map& m, bool b) {
  auto r = m.try_emplace(1);
  while (b) {
    r.first->second.clear(); // expected-error {{use of invalidated dependency 'order'}}
    m.try_emplace(2); // expected-note {{dependency invalidated here}}
  }
}

// Check the mapped type's operations.
struct Unknown {
  int n;
  explicit Unknown(int);
  Unknown(const Unknown&);
  Unknown& operator=(const Unknown&);
};
struct Known {
  int n;
  explicit Known(int i) : n(i) {}
};
void constructors(std::unordered_map<int, Known>& a, std::unordered_map<int, Unknown>& b) {
  a.try_emplace(1, 2);
  b.try_emplace(1, 2); // expected-error {{call to 'Unknown' has no verified lifetime contract}}
}
void trivial_assignment(std::unordered_map<int, Known>& m, const Known& k) {
  int& n = m.at(1).n;
  m.insert_or_assign(1, k);
  ++n;
}
void unknown_assignment(std::unordered_map<int, Unknown>& m, const Unknown& u) {
  m.insert_or_assign(1, u); // expected-error {{call to 'operator=' has no verified lifetime contract}}
}

// Unsupported forms are rejected instead of losing track of the iterator.
void bindings(Map& m) {
  auto [it, inserted] = m.try_emplace(1); // expected-error {{unsupported storage}}
}
void hint(Map& m) {
  m.try_emplace(m.begin(), 1); // expected-error {{call to 'try_emplace' has no verified lifetime contract}}
}
void erase(Map& m) {
  m.erase(1); // expected-error {{call to 'erase' has no verified lifetime contract}}
}
} // namespace app
#else
// expected-no-diagnostics
#endif
