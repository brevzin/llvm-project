// Copyright Jump Trading LLC
// C++ control cases for place-sets.md. Compile only; do not run.
// Compare -Wlifetime-safety-all with -DCHECK_PLACES (see place-sets.md).

#include <vector>

#ifdef CHECK_PLACES
#  if !__has_cpp_attribute(clang::returns_from)
#    error This experiment requires the place-set Clang fork
#  endif
#  define EFFECT(...) [[using clang: __VA_ARGS__]]
namespace [[clang::lifetime_checked]] example {
#else
#  define EFFECT(...)
namespace example {
#endif

using V = std::vector<int>;
using I = V::iterator;

EFFECT(same_sequence(first, last))
void fill(I first, I last, int value) {
    for (; first != last; ++first)
        *first = value;
}

void ordinary() {
    V v{1, 2};
    auto i = v.begin();
    fill(i, v.end(), 42);
    *i = 0;                         // OK: writes don't invalidate int elements
    v.clear();                      // OK: no subsequent use of i
}

int direct() {
    V v{1, 2};
    auto i = v.begin();
    v.clear();
    return *i;                      // place-error {{use of invalidated borrow}}
}

EFFECT(invalidates(v.elements))
void empty_out(V& v) { v.clear(); }

int wrapped() {
    V v{1, 2};
    auto i = v.begin();
    empty_out(v);
    return *i;                      // place-error {{use of invalidated borrow}}
}

int alias() {
    V v{1, 2};
    auto& w = v;
    auto i = v.begin();
    w.clear();
    return *i;                      // place-error {{use of invalidated borrow}}
}

struct Pair { V left, right; };

int field() {
    Pair p{{1}, {2}};
    auto i = p.left.begin();
    p.left.clear();
    return *i;                      // place-error {{use of invalidated borrow}}
}

int sibling() {
    Pair p{{1}, {2}};
    auto i = p.left.begin();
    p.right.clear();
    return *i;                      // OK
}

EFFECT(invalidates(v.elements))
int read_before_clear(V& v, int const& x) {
    int result = x;
    v.clear();
    return result;
}

int allowed_overlap() {
    V v{1, 2};
    return read_before_clear(v, v[0]); // OK: the order matters
}

EFFECT(disjoint(x, v.elements), invalidates(v.elements))
int read_after_clear(V& v, int const& x) {
    v.clear();
    return x;                       // needs a disjointness requirement
}

int overlapping_call() {
    V v{1, 2};
    return read_after_clear(v, v[0]); // place-error {{cannot prove arguments are disjoint}}
}

int disjoint_call() {
    V v{1, 2};
    int x = 3;
    return read_after_clear(v, x);    // OK with that requirement
}

void mismatched(bool c) {
    V a{1, 2}, b{3, 4};
    auto first = c ? a.begin() : b.begin();
    auto last  = c ? b.end() : a.end();
    fill(first, last, 0);           // place-error {{cannot prove arguments belong to the same sequence}}
}

void correlated(bool c) {
    V a{1, 2}, b{3, 4};
    V& v = c ? a : b;
    fill(v.begin(), v.end(), 0);    // OK: same selected sequence
}

void stale_end() {
    V v{1, 2};
    auto last = v.end();
    v.erase(v.begin());
    fill(v.begin(), last, 0);       // place-error {{use of invalidated borrow}}
}

void fresh() {
    V v{1, 2};
    auto i = v.begin();
    while (i != v.end()) {
        if (*i == 1)
            i = v.erase(i);         // OK: returns a fresh iterator
        else
            ++i;
    }
}

int stale_copy() {
    V v{1, 2};
    auto i = v.begin();
    auto old = i;
    i = v.erase(i);
    return *old;                    // place-error {{use of invalidated borrow}}
}

template<class F>
EFFECT(same_sequence(first, last), lifetime_checked(invokes(f, origin(first))))
void visit(I first, I last, F f) {
    for (; first != last; ++first)
        f(*first);
}

void reentrant() {
    V v{1, 2};
    visit(v.begin(), v.end(), [&](int) { v.clear(); }); // place-error {{callback may invalidate the protected sequence}}
}

void copy_out() {
    V src{1, 2}, dst;
    visit(src.begin(), src.end(), [&](int x) { dst.push_back(x); }); // OK with callback effects
}

int escaped_effect() {
    V src{1, 2}, dst{3};
    auto i = dst.begin();
    visit(src.begin(), src.end(), [&](int) { dst.clear(); });
    return *i;                      // place-error {{use of invalidated borrow}}
}

int behind_ref() {
    V a{1}, b{2};
    auto i = a.begin();
    I const& r = i;
    i = b.begin();
    b.clear();
    return *r;                      // place-error {{use of invalidated borrow}}
}

int behind_ref_live() {
    V a{1}, b{2};
    auto i = a.begin();
    I const& r = i;
    i = b.begin();
    a.clear();
    return *r;                      // OK: no longer depends on a
}

EFFECT(lifetime_checked(rebinds(out, origin(other))))
void retarget(I& out, I other) {
    out = other;                    // update the caller's slot
}

int hidden_retarget() {
    V a{1}, b{2};
    auto i = a.begin();
    retarget(i, b.begin());
    b.clear();
    return *i;                      // place-error {{use of invalidated borrow}}
}

EFFECT(same_sequence(first, last))
I find_value(I first, I last, int x) {
    for (; first != last; ++first)
        if (*first == x)
            return first;
    return last;
}

void returned_sequence(bool c, int x) {
    V a{1}, b{2};
    V& v = c ? a : b;
    auto i = find_value(v.begin(), v.end(), x);
    fill(v.begin(), i, 0);          // OK: both return paths preserve the sequence
}

int dangling_temp() {
    auto i = V{1, 2}.begin();
    return *i;                      // place-error {{use of invalidated borrow}}
}

int const& choose(bool c, int const& x, int const& y) {
    return c ? x : y;
}

int dangling_choice(bool c) {
    int x = 0;
    int const& r = choose(c, x, 42);
    return r;                       // place-error {{use of invalidated borrow}}
}

// P1179R1 section 2.4.9: a dependency that needs three back edges.
int delayed_escape(unsigned n) {
    int x = 1;
    int *p = &x, *q = &x, *r = &x;
    {
        int y = 2;
        while (n--) {
            p = q;
            q = r;
            r = &y;
        }
    }
    return *p;                      // place-error {{use of invalidated borrow}}
}

int delayed_refresh(unsigned n) {
    int x = 1;
    int *p = &x, *q = &x, *r = &x;
    {
        int y = 2;
        while (n--) {
            p = q;
            q = r;
            r = &y;
        }
        p = &x;
    }
    return *p;                      // OK: strong update before scope exit
}

void opaque(V&);
void unknown() {
    V v{1, 2};
    opaque(v);                      // place-error {{has no verified lifetime contract}}
}
} // namespace example
