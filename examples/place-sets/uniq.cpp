// Copyright Jump Trading LLC
// Streaming uniq -c, for newline-delimited byte strings on stdin.
#include <cstdio>
#include <vector>

#if !__has_cpp_attribute(clang::returns_from)
#  error Requires the place-set Clang fork
#endif

using Line = std::vector<unsigned char>;
using Cursor = Line::const_iterator;

// The only trusted operations in this file are the stdio boundary.
[[clang::lifetime_checked(trusted)]] int read_byte() { return std::getchar(); }
[[clang::lifetime_checked(trusted)]] void put_byte(int c) { std::putchar(c); }
[[clang::lifetime_checked(trusted)]] void put_count(unsigned long n) { std::printf("%7lu ", n); }
[[clang::lifetime_checked(trusted)]] int finish() {
    return std::ferror(stdin) || std::fflush(stdout) || std::ferror(stdout);
}

[[clang::invalidates(line.elements)]]
bool read_line(Line& line) {
    line.clear();
    int c = read_byte();
    if (c == EOF)
        return false;
    while (c != '\n' && c != EOF) {
        line.push_back(c);
        c = read_byte();
    }
    return true;
}

[[clang::same_sequence(i, end), clang::same_sequence(j, stop)]]
bool equal_lines(Cursor i, Cursor end, Cursor j, Cursor stop) {
    while (i != end && j != stop) {
        if (*i != *j)
            return false;
        ++i;
        ++j;
    }
    return i == end && j == stop;
}

[[clang::invalidates(dst.elements), clang::disjoint(dst, src)]]
void replace(Line& dst, Line const& src) {
    dst.clear();
    for (auto c : src)
        dst.push_back(c);
}

[[clang::same_sequence(first, last)]]
void print_run(Cursor first, Cursor last, unsigned long n) {
    put_count(n);
    for (; first != last; ++first)
        put_byte(*first);
    put_byte('\n');
}

int main() {
    Line prev, line;
    if (!read_line(prev))
        return finish();
    unsigned long n = 1;
    while (read_line(line)) {
        auto first = prev.cbegin();
        auto last = prev.cend();
        if (equal_lines(first, last, line.cbegin(), line.cend())) {
            ++n;
        } else {
            print_run(first, last, n);
            replace(prev, line);
            n = 1;
        }
    }
    print_run(prev.cbegin(), prev.cend(), n);
    return finish();
}
