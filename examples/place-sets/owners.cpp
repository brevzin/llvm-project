// Copyright Jump Trading LLC
// Peter Dimov's examples. Define BAD_OWNER only with -fsyntax-only.
#include <utility>
#include <vector>

using V = std::vector<int>;

V copy_or_empty(V const& v, bool b) {
    if (b)
        return v;
    else
        return {};
}

V value_or_empty(V v, bool b) {
    if (b)
        return v;
    else
        return {};
}

V pass(V v) { return v; }

V take_if(V& v, bool b) {
    if (b)
        return std::move(v);
    else
        return {};
}

bool follows_allocation(bool b) {
    V a{1};
    int& x = a[0];
    auto r = take_if(a, b);
    x = 2;
    return b ? r[0] == 2 : a[0] == 2;
}

int main() {
    V a{42};
    int& x = a[0];
    auto b = copy_or_empty(a, true);
    auto c = value_or_empty(a, false);
    b.clear();
    c.clear();
    if (x != 42)
        return 1;

    auto d = pass(std::move(a));
    a.clear();
    x = 7;
    return d[0] != 7 || !follows_allocation(false) || !follows_allocation(true);
}

#ifdef BAD_OWNER
int maybe_destroyed(bool b) {
    V a{42};
    int& x = a[0];
    auto r = value_or_empty(std::move(a), b); // expected-note {{dependency invalidated here}}
    return x; // expected-error {{use of invalidated dependency}}
}

int still_alive(bool b) {
    V a{42};
    int& x = a[0];
    auto r = take_if(a, b);
    ++x; // OK: either a or r owns the allocation.
    r.clear(); // expected-note {{dependency invalidated here}}
    return x; // expected-error {{use of invalidated dependency}}
}
#endif
