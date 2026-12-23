// Copyright Jump Trading LLC
// Compile only: two deliberately insufficient candidate contracts, not a map.
// build/bin/clang -cc1 -std=c++26 -flifetime-checking -verify -fsyntax-only ideas/place-sets-rehash.cpp

struct [[clang::lifetime_handle]] Cursor {
    [[clang::lifetime_checked(trusted, from(origin(this)))]] int& read();
    [[clang::lifetime_checked(trusted, from(this))]] Cursor& next();
};

struct [[clang::owns(nodes, int, disjoint), clang::owns(order, int, disjoint)]] Chain {
    [[clang::lifetime_checked(trusted, from(this.nodes, this.order))]] Cursor both();
    [[clang::lifetime_checked(trusted, from(this.nodes))]] Cursor nodes_only();
    [[clang::lifetime_checked(trusted, invalidates(this.order))]] void reorder();
};

void cursor(Chain& c) {
    auto it = c.both();
    c.reorder(); // expected-note {{borrow invalidated here}}
    it.next(); // expected-error {{use of invalidated borrow}}
}

void reference(Chain& c) {
    auto it = c.both();
    int& x = it.read();
    c.reorder(); // expected-note {{borrow invalidated here}}
    ++x; // expected-error {{use of invalidated borrow}}
    // The reference should survive. The origin union is too coarse.
}

void missing_dependency(Chain& c) {
    auto it = c.nodes_only();
    int& x = it.read();
    c.reorder();
    ++x;       // OK
    it.next(); // Accepted too: the nodes-only contract omitted a dependency.
}
