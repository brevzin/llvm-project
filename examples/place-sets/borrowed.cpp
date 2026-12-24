// Copyright Jump Trading LLC
// Compile with -std=c++26 -stdlib=libc++ -flifetime-checking.
// Define BAD_BORROW only with -fsyntax-only. Never run dangling uses.
#include <algorithm>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using V = std::vector<int>;
using View = std::span<const int>;

static_assert(!std::ranges::borrowed_range<V>);
static_assert(std::ranges::borrowed_range<View>);

int main() {
    auto blocked = std::ranges::find(V{1, 2, 3}, 2);
    static_assert(std::same_as<decltype(blocked), std::ranges::dangling>);

    V v{1, 2, 3};
    auto i = std::ranges::find(View{v}, 2);
    static_assert(std::same_as<decltype(i), View::iterator>);
    if (*i != 2)
        return 1;

    // The temporary vector lives through this entire comparison.
    if (*std::ranges::find(View{V{1, 2, 3}}, 2) != 2)
        return 2;

    auto p = std::ranges::find(std::string_view{"hello"}, 'e');
    return *p != 'e';
}

#ifdef BAD_BORROW
int dangling_iterator() {
    auto i = std::ranges::find(View{V{1, 2, 3}}, 2); // expected-note {{dependency invalidated here}}
    static_assert(std::same_as<decltype(i), View::iterator>);
    return *i; // expected-error {{use of invalidated dependency}}
}
char dangling_character() {
    auto p = std::ranges::find(std::string_view{std::string("hello")}, 'e'); // expected-note {{dependency invalidated here}}
    return *p; // expected-error {{use of invalidated dependency}}
}
#endif
