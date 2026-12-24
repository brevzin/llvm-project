// Copyright Jump Trading LLC
// What survives an operation on a real std::unordered_map? See README.md.
#include <unordered_map>
#include <vector>

using Map = std::unordered_map<int, int>;

// No annotations. Try -Rlifetime-contract.
Map::iterator lookup(Map& m, int key) { return m.find(key); }
int& value(Map::iterator it) { return it->second; }
void grow(Map& m) { m.rehash(100); }

bool rehash() {
    Map m{{1, 42}};
    auto it = lookup(m, 1);
    int& x = value(it);
    grow(m);
    ++x; // OK: the element didn't move.
    it = lookup(m, 1);
    return it != m.end() && it->second == 43;
}

// Each value owns its own elements.
using Rows = std::unordered_map<int, std::vector<int>>;

void add(Rows& m, int key, int n) { m[key].push_back(n); }

bool nested() {
    Rows m;
    m[1].push_back(42);
    auto& v = m.find(1)->second;
    auto& x = v[0];
    m.rehash(100);
    ++x; // OK: rehashing moves neither the vector
    v.push_back(1); // nor its elements.
    add(m, 2, 0);
    return v[0] == 43 && m.at(1).size() == 2 && m.size() == 2;
}

#ifdef BAD_MAP
void stale_iterator() {
    Map m{{1, 42}};
    auto it = m.find(1);
    int& x = it->second;
    m.rehash(100); // expected-note {{dependency invalidated here}}
    ++x;           // OK
    ++it->second;  // expected-error {{use of invalidated dependency 'order'}}
}

void stale_through_helpers() {
    Map m{{1, 42}};
    auto it = lookup(m, 1);
    grow(m);   // expected-note {{dependency invalidated here}}
    value(it); // expected-error {{use of invalidated dependency}}
}

void stale_reference() {
    Map m{{1, 42}};
    int& x = m.at(1);
    m.clear(); // expected-note {{dependency invalidated here}}
    ++x;       // expected-error {{use of invalidated dependency}}
}

// Three operations, and three different sets of survivors.
void rehash_map() {
    Rows m;
    m[1].push_back(42);
    auto it = m.find(1);
    auto& v = it->second;
    auto& x = v[0];
    m.rehash(100); // expected-note {{dependency invalidated here}}
    ++x;
    v.push_back(1);
    it->second.clear(); // expected-error {{use of invalidated dependency 'order'}}
}

void clear_vector() {
    Rows m;
    m[1].push_back(42);
    auto it = m.find(1);
    auto& v = it->second;
    auto& x = v[0];
    v.clear(); // expected-note {{dependency invalidated here}}
    v.push_back(1);
    it->second.push_back(2);
    ++x; // expected-error {{use of invalidated dependency}}
}

void clear_map() {
    Rows m;
    m[1].push_back(42);
    auto it = m.find(1);
    auto& v = it->second;
    m.clear(); // expected-note {{dependency invalidated here}}
    v.clear(); // expected-error {{use of invalidated dependency}}
}
#endif

int main() {
    return !rehash() || !nested();
}
