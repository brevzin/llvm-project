// Copyright Jump Trading LLC
// Compile BAD_INVARIANT only with -fsyntax-only.
#include <string>
#include <string_view>
#include <vector>

class [[clang::lifetime_checked(stores(fields.elements, contents.elements))]] Table {
    std::vector<char> contents;
    std::vector<std::string_view> fields;

    void index() {
        std::string_view row(contents.data(), contents.size());
        while (true) {
            auto pos = row.find(',');
            fields.push_back(row.substr(0, pos));
            if (pos == row.npos)
                return;
            row.remove_prefix(pos + 1);
        }
    }

public:
    Table() = default;
    Table(const Table& other) : contents(other.contents) { index(); }

    void parse(std::string_view input) {
        fields.clear();
        contents.assign(input.begin(), input.end());
        index();
    }

    Table& operator=(const Table& other) {
        parse({other.contents.data(), other.contents.size()});
        return *this;
    }

    std::string_view operator[](unsigned i) const { return fields[i]; }

    void clear() {
        fields.clear();
        contents.clear();
    }

#ifdef BAD_INVARIANT
    void append_foreign(std::string_view s) {
        fields.push_back(s);
    } // expected-error {{stored dependency violates the storage invariant}}
#endif
};

int main() {
    Table a;
    a.parse(std::string("red,blue"));
    Table b = a;
    Table c;
    c = a;
    a.clear();
    return b[0][0] != 'r' || c[1][0] != 'b';
}

#ifdef BAD_INVARIANT
char stale() {
    Table t;
    t.parse("red,blue");
    auto first = t[0];
    t.clear(); // expected-note {{dependency invalidated here}}
    return first[0]; // expected-error {{use of invalidated dependency}}
}
#endif
