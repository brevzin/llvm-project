// Copyright Jump Trading LLC
// Compile only: compare two insufficient contracts with named dependencies.
// A model of rehash. The third version is what std::unordered_map now uses;
// see examples/place-sets/map.cpp.
// build/bin/clang -cc1 -std=c++26 -flifetime-checking -verify -fsyntax-only ideas/place-sets-rehash.cpp

struct [[clang::lifetime_handle]] Cursor {
    [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int& read();
    [[clang::lifetime_checked(trusted, returns_from(this))]] Cursor& next();
};

struct [[clang::depends_on(nodes, order), clang::sequence(order)]] Position {
    [[clang::lifetime_checked(trusted, returns_from(this.nodes))]] int& read();
    [[clang::lifetime_checked(trusted, returns_from(this))]] Position& next();
};

struct [[clang::owns(nodes, int, disjoint), clang::owns(order, int, disjoint)]] Chain {
    [[clang::lifetime_checked(trusted, returns_from(nodes = this.nodes, order = this.order))]]
    Position begin();
    [[clang::lifetime_checked(trusted, returns_from(this.nodes, this.order))]] Cursor both();
    [[clang::lifetime_checked(trusted, returns_from(this.nodes))]] Cursor nodes_only();
    [[clang::lifetime_checked(trusted, invalidates(this.order))]] void reorder();
};

void separate_dependencies(Chain& c) {
    auto it = c.begin();
    int& x = it.read();
    c.reorder(); // expected-note {{dependency invalidated here}}
    ++x;       // OK: the reference depends only on the node.
    it.read(); // expected-error {{use of invalidated dependency 'order'}}
}

void cursor(Chain& c) {
    auto it = c.both();
    c.reorder(); // expected-note {{dependency invalidated here}}
    it.next(); // expected-error {{use of invalidated dependency}}
}

void reference(Chain& c) {
    auto it = c.both();
    int& x = it.read();
    c.reorder(); // expected-note {{dependency invalidated here}}
    ++x; // expected-error {{use of invalidated dependency}}
    // The reference should survive. The origin union is too coarse.
}

void missing_dependency(Chain& c) {
    auto it = c.nodes_only();
    int& x = it.read();
    c.reorder();
    ++x;       // OK
    it.next(); // Accepted too: the nodes-only contract omitted a dependency.
}
