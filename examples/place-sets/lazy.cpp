// Copyright Jump Trading LLC
// Compile with -std=c++26 -stdlib=libc++ -flifetime-checking -Rlifetime-contract.
// BAD_LAZY is for -fsyntax-only only.
#include <ranges>
#include <string>
#include <string_view>

auto split(std::string_view s) {
    return s | std::views::split(',')
             | std::views::transform([](auto r) { return std::string_view(r); });
}

int main() {
    std::string s = "red,blue";
    auto words = split(s);
    auto i = words.begin();
    ++i;
    auto second = *i;
    auto first = *split(s).begin(); // The pipeline dies. The token survives.
    return first[0] != 'r' || second[0] != 'b';
}

#ifdef BAD_LAZY
char parent(std::string_view s) {
    auto i = split(s).begin(); // expected-note {{dependency invalidated here}}
    return (*i)[0]; // expected-error {{use of invalidated dependency}}
}
char source() {
    auto token = *split(std::string("red,blue")).begin(); // expected-note {{dependency invalidated here}}
    return token[0]; // expected-error {{use of invalidated dependency}}
}
#endif
