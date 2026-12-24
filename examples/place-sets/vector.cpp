// Copyright Jump Trading LLC
// Interface sketch, not a replacement for std::vector. Compile only:
// build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only -flifetime-checking -Rlifetime-contract examples/place-sets/vector.cpp
// Add -DBAD_VECTOR -Xclang -verify (without -Rlifetime-contract) for negative cases.
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace blog {

// The actual libc++ policy is shared with its relocation implementation.
template<class T>
using relocation_source =
#ifdef __cpp_exceptions
    std::conditional_t<!std::is_nothrow_move_constructible_v<T> &&
                       std::is_copy_constructible_v<T>, const T&, T&&>;
#else
    T&&;
#endif

template<class T>
struct [[clang::depends_on(elements)]] iter {
    using value_type = std::remove_const_t<T>;
    using difference_type = std::ptrdiff_t;
    using iterator_category = std::forward_iterator_tag;
    using pointer = T*;
    using reference = T&;

    [[clang::points_into(elements)]] T* p = nullptr;
    iter() = default;

    [[clang::returns_from(elements = origin(q))]]
    explicit iter(T* q) : p(q) {}

    template<class U>
    requires std::is_same_v<const U, T>
    [[clang::returns_from(elements = other.elements)]]
    iter(const iter<U>& other) : p(other.p) {}

    [[clang::returns_from(this.elements)]]
    T& operator*() const { return *p; }

    [[clang::returns_from(this)]]
    iter& operator++() { ++p; return *this; }

    [[clang::returns_from(this)]]
    iter operator++(int) { auto old = *this; ++*this; return old; }

    [[clang::same_sequence(a, b)]]
    friend bool operator==(iter a, iter b) { return a.p == b.p; }
};

template<class T>
class vector;

// copies() checks how each element is read and constructed. It trusts begin(),
// ++ and ==, so list the ranges whose traversal is known to be harmless.
template<class R>
struct audited_range : std::false_type {};
template<class T>
struct audited_range<vector<T>> : std::true_type {};
template<class T>
struct audited_range<std::vector<T>> : std::negation<std::is_same<T, bool>> {};

// Default allocator; no vector<bool> specialization. The checked iterator
// bodies target arithmetic elements. Storage management is trusted.
template<class T>
class [[clang::owns(elements, T, disjoint)]] vector {
    [[clang::points_into(elements)]] T* first;
    [[clang::points_into(elements)]] T* last;
    [[clang::points_into(elements)]] T* cap;

public:
    using iterator = iter<T>;
    using const_iterator = iter<const T>;
    using size_type = std::size_t;
    using reference = T&;

    [[clang::lifetime_checked(trusted, empty(this.elements))]]
    vector();

    [[clang::lifetime_when(__is_arithmetic(T)), clang::lifetime_checked(trusted)]]
    explicit vector(size_type n);

    [[clang::lifetime_when(__is_arithmetic(T)), clang::lifetime_checked(trusted)]]
    vector(size_type n, const T& value);

    [[clang::lifetime_checked(trusted, copies(this.elements, init))]]
    vector(std::initializer_list<T> init);

    [[clang::lifetime_checked(trusted, copies(this.elements, src.elements))]]
    vector(const vector& src);

    // The iterator's operator* determines the source of each element.
    template<std::ranges::forward_range R>
    [[clang::lifetime_when(audited_range<std::remove_cvref_t<R>>::value),
      clang::lifetime_checked(trusted, copies(this.elements, range))]]
    vector(std::from_range_t, R&& range);

    [[clang::lifetime_checked(trusted, copies(this.elements, src.elements), returns_from(this))]]
    vector& operator=(const vector& src);

    [[clang::lifetime_checked(trusted, copies(this.elements, init), returns_from(this))]]
    vector& operator=(std::initializer_list<T> init);

    [[clang::lifetime_checked(trusted, transfers(src.elements, this.elements))]]
    vector(vector&& src) noexcept;

    [[clang::lifetime_checked(trusted, transfers(src.elements, this.elements), returns_from(this))]]
    vector& operator=(vector&& src) noexcept;

    [[clang::lifetime_checked(trusted)]]
    ~vector();

    [[clang::returns_from(this.elements)]]
    iterator begin() { return iterator(first); }
    [[clang::returns_from(this.elements)]]
    iterator end() { return iterator(last); }
    [[clang::returns_from(this.elements)]]
    const_iterator begin() const { return const_iterator(first); }
    [[clang::returns_from(this.elements)]]
    const_iterator end() const { return const_iterator(last); }

    [[clang::returns_from(this.elements)]]
    T* data() { return first; }
    [[clang::returns_from(this.elements)]]
    const T* data() const { return first; }

    [[clang::lifetime_checked]]
    size_type size() const { return static_cast<size_type>(last - first); }
    [[clang::lifetime_checked]]
    size_type capacity() const { return static_cast<size_type>(cap - first); }
    [[clang::lifetime_checked]]
    bool empty() const { return first == last; }

    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    T& operator[](size_type i);
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    const T& operator[](size_type i) const;
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    T& front();
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    const T& front() const;
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    T& back();
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]]
    const T& back() const;

    [[clang::lifetime_checked(trusted, clears(this.elements))]]
    void clear();

    [[clang::lifetime_checked(trusted, relocates(this.elements, relocation_source))]]
    void reserve(size_type n);

    template<class... Args>
    [[clang::lifetime_checked(trusted,
        constructs(this.elements, args...),
        relocates(this.elements, relocation_source),
        returns_from(this.elements))]]
    T& emplace_back(Args&&... args);

    [[clang::lifetime_checked(effects_of)]]
    void push_back(const T& x) { emplace_back(x); }
    [[clang::lifetime_checked(effects_of)]]
    void push_back(T&& x) { emplace_back(std::move(x)); }

    [[clang::lifetime_checked(trusted, destroys(this.elements))]]
    void pop_back();

    // Moves the tail down with T's assignment, which these clauses don't check.
    [[clang::lifetime_when(std::is_arithmetic<T>::value),
      clang::lifetime_checked(trusted, same_sequence(pos, this.elements),
                              destroys(this.elements), returns_from(this.elements))]]
    iterator erase(const_iterator pos);

    [[clang::lifetime_checked(trusted, exchanges(other.elements, this.elements))]]
    void swap(vector& other);
};

using V = vector<int>;
void zero(V::iterator first, V::iterator last) {
    std::fill(first, last, 0);
}

static_assert(std::forward_iterator<V::iterator>);

void example() {
    V v(3, 42);
    zero(v.begin(), v.end());
    v.push_back(v[0]);
    v.push_back(42);
    int& x = v.emplace_back(v[0]);
    V w = std::move(v);
    v.clear();
    ++x;
    auto it = w.erase(w.begin());
    ++*it;
    w.pop_back();
}

void copies() {
    vector<std::string_view> a{"one", "two"};
    auto b = a;
    a = {"three"};
    a = b;
    b.clear();
    (void)a.front()[0];

    std::vector<std::string> words{"hello"};
    vector<std::string_view> c(std::from_range, words);
    (void)c.front()[0];
}

void nested() {
    vector<V> rows;
    auto& row = rows.emplace_back();
    row.push_back(42);
    int& x = row[0];
    rows.reserve(rows.capacity() + 1);
    ++x; // The inner vector transferred its storage.
}

#ifdef BAD_VECTOR
void range() {
    std::vector<std::string> words{"hello"};
    vector<std::string_view> v(std::from_range, words);
    words.clear(); // expected-note {{dependency invalidated here}}
    (void)v.front()[0]; // expected-error {{use of invalidated dependency}}
}
void overwritten() {
    V a{1}, b{2};
    int& old = a[0];
    a = b; // expected-note {{dependency invalidated here}}
    ++old; // expected-error {{use of invalidated dependency}}
}
void wrong_pair() {
    V a{1}, b{2};
    zero(a.begin(), b.end()); // expected-error {{cannot prove arguments belong to the same sequence}}
}
void stale() {
    V v{1};
    auto i = v.begin();
    v.clear(); // expected-note {{dependency invalidated here}}
    ++*i; // expected-error {{use of invalidated dependency}}
}
void stale_after_pop() {
    V v(2, 1);
    int& x = v.back();
    v.pop_back(); // expected-note {{dependency invalidated here}}
    ++x; // expected-error {{use of invalidated dependency}}
}
void stale_after_erase() {
    V v{1, 2};
    auto old = v.begin();
    auto fresh = v.erase(old); // expected-note {{dependency invalidated here}}
    ++*fresh;
    ++*old; // expected-error {{use of invalidated dependency}}
}
void wrong_erase() {
    V a{1}, b{2};
    a.erase(b.begin()); // expected-error {{cannot prove arguments belong to the same sequence}}
}

// The operations below could do anything, including invalidate their operands.
struct Word { int n; Word& operator=(const Word&); };
void unknown_assignment(vector<Word>& v, vector<Word>::const_iterator i) {
    v.erase(i); // expected-error {{call to 'erase' has no verified lifetime contract}}
}
struct [[clang::depends_on(elements)]] Unknown {
    using value_type = int;
    using difference_type = std::ptrdiff_t;
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]] int& operator*() const;
    Unknown& operator++();
    Unknown operator++(int);
    friend bool operator==(Unknown, Unknown);
};
struct [[clang::owns(elements, int, disjoint)]] Range {
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]] Unknown begin() const;
    [[clang::lifetime_checked(trusted, returns_from(this.elements))]] Unknown end() const;
};
void unknown_traversal(Range& r) {
    V v(std::from_range, r); // expected-error {{call to 'vector' has no verified lifetime contract}}
}
#endif
} // namespace blog
