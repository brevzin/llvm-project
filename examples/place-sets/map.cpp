// Copyright Jump Trading LLC
// What survives an operation on a real std::unordered_map? See README.md.
#include <unordered_map>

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
#endif

int main() {
    return !rehash();
}
