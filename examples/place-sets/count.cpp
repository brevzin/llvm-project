// Copyright Jump Trading LLC
// C++ port of llvm/utils/count/count.c for ordinary byte streams.
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#include <cstdio>
#include <cstdlib>
#include <vector>

#if !__has_cpp_attribute(clang::returns_from)
#  error Requires the place-set Clang fork
#endif

[[clang::lifetime_checked(trusted)]]
std::size_t read_chunk(char* p, std::size_t capacity) {
    return std::fread(p, 1, capacity, stdin);
}

std::size_t count_lines() {
    std::vector<char> buffer(4096);
    std::size_t lines = 0;
    std::size_t n = buffer.size();
    while (n == buffer.size()) {
        n = read_chunk(buffer.data(), buffer.size());
        auto p = buffer.begin();
        for (std::size_t i = 0; i != n; ++i) {
            if (*p == '\n')
                ++lines;
            ++p;
        }
    }
    return lines;
}

// The prototype doesn't model argv (char**), strtoul's output parameter or
// variadic stdio. Keep argument handling and error reporting outside the core.
[[clang::lifetime_checked(trusted)]]
int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <expected line count>\n", argv[0]);
        return 2;
    }
    char* end;
    auto expected = std::strtoul(argv[1], &end, 10);
    if (*end != '\0' && end != argv[1]) {
        std::fprintf(stderr, "%s: invalid count argument '%s'\n", argv[0], argv[1]);
        return 2;
    }
    auto actual = count_lines();
    if (!std::feof(stdin)) {
        std::fprintf(stderr, "%s: error reading stdin\n", argv[0]);
        return 3;
    }
    if (actual != expected) {
        std::fprintf(stderr, "Expected %lu lines, got %zu.\n", expected, actual);
        return 1;
    }
    return 0;
}
