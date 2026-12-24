// Copyright Jump Trading LLC
// Compile with -std=c++26 -stdlib=libc++ -flifetime-checking -Rlifetime-contract.
// BAD_RANGES is for -fsyntax-only only.
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

using Words = std::vector<std::string>;
using Views = std::vector<std::string_view>;

// The same line in all four functions. Only the range's elements differ.
Views from_words(const Words& words) {
    return Views(std::from_range, words);                // const string&
}
Views from_references(const Words& words) {
    auto r = words | std::views::transform([](const std::string& s) -> const std::string& { return s; });
    return Views(std::from_range, r);                    // const string&
}
Views from_views(const Words& words) {
    auto r = words | std::views::transform([](std::string_view s) { return s.substr(1); });
    return Views(std::from_range, r);                    // string_view
}
#ifdef BAD_RANGES
Views from_copies(const Words& words) {
    auto copies = words | std::views::transform([](const std::string& s) { return s; }); // expected-note {{each 'std::string' is destroyed before the next is read}}
    return Views(std::from_range, copies);               // expected-error {{stored dependency refers to a temporary element of the range}}
}
#endif

// Owning the new strings instead is fine, even after the originals are gone.
Words own_copies(const Words& words) {
    auto copies = words | std::views::transform([](const std::string& s) { return s; });
    return Words(std::from_range, copies);
}

int main() {
    Words words;
    words.emplace_back("hello");
    auto a = from_words(words), b = from_references(words), c = from_views(words);
    bool ok = a[0][0] == 'h' && b[0][0] == 'h' && c[0][0] == 'e';

    auto mine = own_copies(words);
    words.clear();
    return !(ok && mine[0][0] == 'h');
}

#ifdef BAD_RANGES
char growth() {
    Words words{"hello"};
    auto v = from_references(words);
    words.emplace_back("world"); // expected-note {{dependency invalidated here}}
    return v[0][0];              // expected-error {{use of invalidated dependency}}
}
char source() {
    auto v = from_views({"hello"}); // expected-note {{dependency invalidated here}}
    return v[0][0];                 // expected-error {{use of invalidated dependency}}
}
#endif
