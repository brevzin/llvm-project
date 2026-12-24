// Copyright Jump Trading LLC
// Compile with -std=c++26 -stdlib=libc++ -flifetime-checking -Rlifetime-contract.
// Define BAD_SPLIT only with -fsyntax-only: these examples intentionally dangle.
#include <string>
#include <string_view>
#include <vector>

template<class Part>
std::vector<Part> split_as(std::string_view input, char delim) {
    std::vector<Part> result;
    while (true) {
        auto pos = input.find(delim);
        result.emplace_back(input.substr(0, pos));
        if (pos == input.npos)
            return result;
        input.remove_prefix(pos + 1);
    }
}

auto split(std::string_view input, char delim) {
    return split_as<std::string_view>(input, delim);
}

auto split_copy(std::string_view input, char delim) {
    return split_as<std::string>(input, delim);
}

int main() {
    std::string s = "red,blue";
    auto views = split(s, ',');
    auto copies = split_copy(s, ',');
    auto literals = split("a,,b,", ',');
    if (views.size() != 2 || views[1][0] != 'b')
        return 1;
    s.clear(); // expected-note {{dependency invalidated here}}
    if (copies[1][0] != 'b' || literals.size() != 4 || literals[1].size() != 0)
        return 2;
#ifdef BAD_SPLIT
    return views[1][0]; // expected-error {{use of invalidated dependency}}
#else
    return literals[2][0] != 'b';
#endif
}

#ifdef BAD_SPLIT
char temporary() {
    auto parts = split(std::string("red,blue"), ','); // expected-note {{dependency invalidated here}}
    return parts[1][0]; // expected-error {{use of invalidated dependency}}
}

auto escape() {
    std::string local = "red,blue";
    return split(local, ','); // expected-error {{stored dependency escapes its source}}
}
#endif
