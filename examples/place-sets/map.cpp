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

// Inserting can rehash, so it affects old iterators. Assigning can destroy the
// old value's contents, so it also affects references to those.
bool insert() {
    Rows m;
    m[1].push_back(42);
    auto& v = m.at(1);
    auto& x = v[0];
    m.try_emplace(2);
    ++x; // OK: insertion doesn't move an existing element.
    if (x != 43)
        return false;
    m.insert_or_assign(1, std::vector<int>{});
    v.push_back(1); // OK: v is still the same vector.

    auto r = m.try_emplace(3, 2, 7); // The new vector is {7, 7}.
    r.first->second.push_back(8);
    return v.size() == 1 && r.second && m.at(3).size() == 3;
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

void old_iterator() {
    Rows m;
    m[1].push_back(42);
    auto it = m.find(1);
    m.try_emplace(2); // expected-note {{dependency invalidated here}}
    it->second.clear(); // expected-error {{use of invalidated dependency 'order'}}
}

void assigned_value() {
    Rows m;
    m[1].push_back(42);
    auto& v = m.at(1);
    auto& x = v[0];
    m.try_emplace(2);
    ++x;
    m.insert_or_assign(1, std::vector<int>{}); // expected-note {{dependency invalidated here}}
    v.push_back(1);
    ++x; // expected-error {{use of invalidated dependency}}
}
#endif

int main() {
    return !rehash() || !nested() || !insert();
}
