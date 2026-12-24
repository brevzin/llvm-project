// Copyright Jump Trading LLC
// Step 10. Compile only, never run. Several bodies intentionally dangle.
// See place-sets-effects.md. Updated for Step 11.
// Compile with -std=c++26 -stdlib=libc++ -fsyntax-only -Xclang -verify
// and -Xclang -verify-ignore-unexpected=note.

#include <functional>
#include <type_traits>
#include <vector>

using V = std::vector<int>;

namespace [[clang::lifetime_checked]] target {
// Neither template instantiation nor overload resolution distinguishes these.
auto clearer(V& v) { return [&v] { v.clear(); }; }

template<class F>
void after(F fn, int& x) { fn(); ++x; }

template<class F>
void before(F fn, int& x) { ++x; fn(); }

void one_specialization() {
    V a{1}, b{2};
    auto ca = clearer(a), cb = clearer(b);
    static_assert(std::is_same_v<decltype(ca), decltype(cb)>);
    after(cb, a[0]);  // safe
    after(ca, a[0]);  // expected-error {{callback may invalidate a dependency used after invocation}}
}

void changed_order() {
    V a{1};
    before(clearer(a), a[0]); // safe
}
} // namespace target

namespace [[clang::lifetime_checked]] baseline {
// Compare inference with explicit contextual replay.
template<class F>
void plain(F fn, int& x) { fn(); ++x; }

void plain_control() {
    V a{1}, b{2};
    plain([&] { b.clear(); }, a[0]);
}

template<class F>
[[clang::lifetime_checked(contextual)]]
void replay_ref(F fn, int& x) { fn(); ++x; }

void reference_control() {
    V a{1}, b{2};
    replay_ref([&] { b.clear(); }, a[0]);
}

// Change only the form of the borrow to a supported by-value handle.
template<class F>
[[clang::lifetime_checked(contextual)]]
void replay_after(F fn, int* p) {
    fn();
    ++*p; // expected-error {{use of invalidated dependency}}
}

template<class F>
[[clang::lifetime_checked(contextual)]]
void replay_before(F fn, int* p) { ++*p; fn(); }

void replay_safe() {
    V a{1}, b{2};
    replay_after([&] { b.clear(); }, a.data());
    replay_before([&] { a.clear(); }, a.data());
}

void replay_unsafe() {
    V a{1};
    replay_after([&] { a.clear(); }, a.data()); // expected-note {{in checked call here}}
}

// The modular contract promises neither an exact count nor last-use ordering.
// Adapt fn to take a dummy integer for the current invokes implementation.
template<class F>
[[clang::lifetime_checked(invokes(fn, origin(p)))]]
void protected_after(F fn, int* p) { fn(0); ++*p; }

template<class F>
[[clang::lifetime_checked(invokes(fn, origin(p)))]]
void protected_before(F fn, int* p) { ++*p; fn(0); }

void disjoint() {
    V a{1}, b{2};
    protected_after([&](int) { b.clear(); }, a.data());
}

void overlap() {
    V a{1};
    protected_after([&](int) { a.clear(); }, a.data()); // expected-error {{callback may invalidate the protected sequence}}
}

void overprotected() {
    V a{1};
    protected_before([&](int) { a.clear(); }, a.data()); // expected-error {{callback may invalidate the protected sequence}}
}

void hidden_effect() {
    V a{1}, b{2};
    auto j = b.begin();
    protected_after([&](int) { b.clear(); }, a.data());
    ++j; // expected-error {{use of invalidated dependency}}
}

template<class F>
[[clang::lifetime_checked(contextual)]]
void once(F f) { f(); }

template<class F>
[[clang::lifetime_checked(contextual)]]
void twice(F f) { f(); f(); }

void once_safe() {
    V b{2};
    int* p = b.data();
    once([&] { ++*p; b.clear(); });
}

void twice_unsafe() {
    V b{2};
    int* p = b.data();
    twice([&] { ++*p; b.clear(); }); // expected-error {{use of invalidated dependency}}
}

void fictitious_second_call() {
    V a{1}, b{2};
    int* p = b.data();
    protected_after([&](int) { ++*p; b.clear(); }, a.data()); // expected-error {{use of invalidated dependency}}
}

void certain_rebind() {
    V a{1}, b{2};
    int* p = a.data();
    once([&] { p = b.data(); });
    a.clear();
    ++*p;
}

void fictitious_zero_calls() {
    V a{1}, b{2};
    int* p = a.data();
    protected_after([&](int) { p = b.data(); }, a.data());
    a.clear();
    ++*p; // expected-error {{use of invalidated dependency}}
}

void rebound_then_expired() {
    V a{1}, b{2};
    int* p = a.data();
    protected_after([&](int) { p = b.data(); b.clear(); }, a.data());
    ++*p; // expected-error {{use of invalidated dependency}}
}

// A capture of a slot isn't a snapshot. The first call reads a, then the
// second call reads b. The original target in a remains live throughout.
void stateful_repeat() {
    V a{1}, b{2};
    int* p = a.data();
    twice([&] { ++*p; p = b.data(); b.clear(); }); // expected-error {{use of invalidated dependency}}
}

// Same two operations, same affected places. Only their order differs.
template<class First, class Second>
[[clang::lifetime_checked(contextual)]]
void sequence(First a, Second b) { a(); b(); }

void ordered() {
    V v{1};
    int* p = v.data();
    sequence([&] { ++*p; }, [&] { v.clear(); });
}

void reversed() {
    V v{1};
    int* p = v.data();
    sequence([&] { v.clear(); }, [&] { ++*p; }); // expected-error {{use of invalidated dependency}}
}

// Mutation alone is allowed. It does not retire the element.
void alias_not_invalidation() {
    V a{1};
    protected_after([&](int) { a[0] = 42; }, a.data());
}

void indirect(void (*fn)()) { fn(); } // expected-error {{unsupported parameter type}}
void erased(std::function<void()>& fn) {
    fn(); // expected-error {{has no verified lifetime contract}}
}
} // namespace baseline

// Model just the *caller* side of a virtual slot bound. The abstract regions
// and imports stand in for an upcast mapping which the fork does NOT check.
namespace slot {
struct [[clang::owns(base, int), clang::owns(extension, int)]] Interface {
    [[clang::lifetime_checked(trusted, returns_from(this.base))]] int& base_value();
    [[clang::lifetime_checked(trusted, returns_from(this.extension))]] int& hidden_value();
    // Closed stand-in: the declared bound does not cover unknown overrides.
    [[clang::lifetime_checked(trusted, destroys(this.extension))]] virtual void touch() final {}
};

[[clang::destroys(b.extension)]]
void insufficient(Interface& b, int& x) {
    b.touch();
    ++x; // expected-error {{use of invalidated dependency}}
}

[[clang::destroys(b.extension), clang::disjoint(x, b.extension)]]
void after(Interface& b, int& x) {
    b.touch();
    ++x;
}

[[clang::destroys(b.extension)]]
void before(Interface& b, int& x) {
    ++x;
    b.touch();
}

[[clang::destroys(b.extension)]]
void visible(Interface& b) { after(b, b.base_value()); }

[[clang::destroys(b.extension)]]
void hidden(Interface& b) {
    after(b, b.hidden_value()); // expected-error {{cannot prove arguments are disjoint}}
}

[[clang::destroys(b.extension)]]
void last_use(Interface& b) { before(b, b.hidden_value()); }

[[clang::destroys(b.extension)]]
void not_last(Interface& b) {
    auto& x = b.hidden_value();
    before(b, x);
    ++x; // expected-error {{use of invalidated dependency}}
}
} // namespace slot
