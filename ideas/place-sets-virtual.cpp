// Copyright Jump Trading LLC
// Compile only; several functions deliberately use invalidated borrows.
// build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only ideas/place-sets-virtual.cpp
// See place-sets.md, "Open question: virtual dispatch". Only the first
// example exercises the checker today. The others are future test cases.

#include <vector>

using V = std::vector<int>;

namespace trusted_base {
// The trusted body is honest, but it need not run.
struct [[clang::lifetime_region(items)]] Base {
    V v{1};
    [[clang::lifetime_checked(trusted)]] virtual void touch() {}
};
struct Derived : Base {
    void touch() override { v.clear(); }
};

[[clang::lifetime_checked]] int read(Base& b) {
    auto i = b.v.begin();
    b.touch(); // expected-error {{virtual dispatch has no lifetime contract covering overrides}}
    return *i; // dangling when called with Derived
}
} // namespace trusted_base

namespace derived_storage {
struct Base {
    V a{1};
    virtual void touch() {}
};
struct Derived : Base {
    V b{2};
    void touch() override { b.clear(); }
};

// The body has no way to name Derived::b. It still has to account for it.
void f(Base& base, int& x) {
    base.touch();
    ++x;
}

void hidden_alias() {
    Derived d;
    f(d, d.b[0]); // must reject: x dies during touch()
}

// Precision targets assuming the virtual contract permits invalidating only
// storage owned by the derived part. These are independent calls.
int keep_base(Derived& d) {
    auto i = d.a.begin();
    Base& base = d;
    base.touch();
    return *i; // OK under that contract
}

int lose_derived(Derived& d) {
    auto j = d.b.begin();
    Base& base = d;
    base.touch();
    return *j; // must reject
}

int qualified(Derived& d) {
    auto j = d.b.begin();
    Base& base = d;
    base.Base::touch(); // suppresses virtual dispatch; the empty body runs
    return *j; // OK if the direct implementation has a narrower contract
}
} // namespace derived_storage

namespace external_storage {
struct Base {
    V a{1};
    virtual void touch() {}
};
struct Derived : Base {
    V* target;
    void touch() override { target->clear(); }
};

int unrelated_object() {
    V outside{3};
    Derived d;
    d.target = &outside;
    auto i = outside.begin();
    Base& base = d;
    base.touch();
    return *i; // dangling even if we invalidated everything owned by d
}

int back_into_base() {
    Derived d;
    d.target = &d.a;
    auto i = d.a.begin();
    Base& base = d;
    base.touch();
    return *i; // the external dependency can also alias the base's storage
}
} // namespace external_storage
