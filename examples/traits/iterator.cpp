// Copyright 2026 Jump Trading LLC
//
// Iterator: deducing associated types through compound return types
// (std::optional<Item>) and falling back to member type aliases on Self.

#include "traits.hpp"
#include <cassert>
#include <optional>
#include <utility>

trait!(Iterator) {
    typename Item;
    auto next() -> std::optional<Item>;
}

// 1. Deducing Item directly from next() -> std::optional<int> (no alias needed)
struct Counter {
    int cur = 0;
    int end = 3;
    auto next() -> std::optional<int> {
        if (cur < end) {
            return cur++;
        }
        return std::nullopt;
    }
};
static_assert(traits::models<Counter, Iterator>);
static_assert(std::same_as<Iterator::Item<Counter>, int>);

// 2. Member alias on Self alongside std::optional<int>
struct Implicit {
    using Item = int;
    int cur = 0;
    auto next() -> std::optional<int> {
        return cur < 2 ? std::optional<int>(cur++) : std::nullopt;
    }
};
static_assert(traits::models<Implicit, Iterator>);
static_assert(std::same_as<Iterator::Item<Implicit>, int>);

// 3. Member alias on Self when next() returns something convertible to
//    std::optional<Item> rather than std::optional<Item> itself
struct MaybeInt {
    int v;
    bool has;
    operator std::optional<int>() const { return has ? std::optional<int>(v) : std::nullopt; }
};
struct Convertible {
    using Item = int;
    int cur = 0;
    auto next() -> MaybeInt { return {cur++, cur <= 2}; }
};
static_assert(traits::models<Convertible, Iterator>);
static_assert(std::same_as<Iterator::Item<Convertible>, int>);

struct MissingAlias {
    auto next() -> MaybeInt { return {0, false}; }
};
static_assert(not traits::models<MissingAlias, Iterator>);

// 4. Explicit impl (with and without explicit alias)
struct Explicit {
    int cur = 0;
};
template <>
struct traits::impl<Iterator, Explicit> {
    using Item = int;
    static auto next(Explicit& e) -> std::optional<int> {
        return e.cur < 2 ? std::optional<int>(e.cur++) : std::nullopt;
    }
};
static_assert(traits::models<Explicit, Iterator>);
static_assert(std::same_as<Iterator::Item<Explicit>, int>);

struct ExplicitDeduced {
    int cur = 0;
};
template <>
struct traits::impl<Iterator, ExplicitDeduced> {
    static auto next(ExplicitDeduced& e) -> std::optional<int> {
        return e.cur < 2 ? std::optional<int>(e.cur++) : std::nullopt;
    }
};
static_assert(traits::models<ExplicitDeduced, Iterator>);
static_assert(std::same_as<Iterator::Item<ExplicitDeduced>, int>);

// Named conformance: when an impl exists, Self's own member aliases are ignored.
struct ImplIgnoresSelfAlias {
    using Item = int;
};
template <>
struct traits::impl<Iterator, ImplIgnoresSelfAlias> {
    static auto next(ImplIgnoresSelfAlias&) -> MaybeInt { return {0, false}; }
};
static_assert(not traits::models<ImplIgnoresSelfAlias, Iterator>);

// 5. Multiple associated types and repeated placeholders
trait!(PairProducer) {
    typename First;
    typename Second;
    auto get() const -> std::pair<First, Second>;
}
struct MyPair {
    auto get() const -> std::pair<int, double> { return {1, 2.5}; }
};
static_assert(traits::models<MyPair, PairProducer>);
static_assert(std::same_as<PairProducer::First<MyPair>, int>);
static_assert(std::same_as<PairProducer::Second<MyPair>, double>);

trait!(SamePair) {
    typename T;
    auto get() const -> std::pair<T, T>;
}
struct GoodPair {
    auto get() const -> std::pair<int, int> { return {1, 2}; }
};
struct BadPair {
    auto get() const -> std::pair<int, double> { return {1, 2.5}; }
};
static_assert(traits::models<GoodPair, SamePair>);
static_assert(std::same_as<SamePair::T<GoodPair>, int>);
static_assert(not traits::models<BadPair, SamePair>);

// 6. Pointer / cv / array / function-pointer patterns
trait!(Peekable) {
    typename Item;
    auto peek() const -> Item const*;
}
struct Box {
    int x = 42;
    auto peek() const -> int const* { return &x; }
};
static_assert(traits::models<Box, Peekable>);
static_assert(std::same_as<Peekable::Item<Box>, int>);

trait!(Triple) {
    typename Elem;
    auto data() const -> Elem const (&)[3];
}
struct ThreeInts {
    int a[3] = {1, 2, 3};
    auto data() const -> int const (&)[3] { return a; }
};
static_assert(traits::models<ThreeInts, Triple>);
static_assert(std::same_as<Triple::Elem<ThreeInts>, int>);

trait!(Endomorphism) {
    typename T;
    auto fn() const -> T (*)(T);
}
struct Inc {
    static auto step(int x) -> int { return x + 1; }
    auto fn() const -> int (*)(int) { return step; }
};
static_assert(traits::models<Inc, Endomorphism>);
static_assert(std::same_as<Endomorphism::T<Inc>, int>);

int main() {
    Counter c;
    int sum = 0;
    while (auto v = Iterator::next(c)) {
        sum += *v;
    }
    assert(sum == 3);

    Convertible conv;
    sum = 0;
    while (auto v = Iterator::next(conv)) {
        sum += *v;
    }
    assert(sum == 1);

    Explicit exp;
    sum = 0;
    while (auto v = Iterator::next(exp)) {
        sum += *v;
    }
    assert(sum == 1);

    MyPair mp;
    auto [a, b] = PairProducer::get(mp);
    assert(a == 1 && b == 2.5);

    Box box;
    assert(*Peekable::peek(box) == 42);
}
