// Copyright Jump Trading LLC
// One unquoted comma-separated row. BAD_MOVE is for -fsyntax-only only.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

template<class Storage>
struct Table {
    Storage contents;
    std::vector<std::string_view> fields;
};

void index_row(std::vector<std::string_view>& fields, std::string_view row) {
    while (true) {
        auto pos = row.find(',');
        fields.push_back(row.substr(0, pos));
        if (pos == row.npos)
            return;
        row.remove_prefix(pos + 1);
    }
}

Table<std::vector<char>> parse(std::string_view input) {
    Table<std::vector<char>> t;
    t.contents.assign(input.begin(), input.end());
    index_row(t.fields, {t.contents.data(), t.contents.size()});
    return t;
}

int main() {
    auto a = parse(std::string("red,blue"));
    auto copy = a;
    copy.contents.clear(); // The copied views still borrow a's characters.
    auto b = std::move(a);
    a.contents.clear();
    return b.fields.size() != 2 || b.fields[1][0] != 'b' || copy.fields[0][0] != 'r';
}

#ifdef BAD_MOVE
char copied() {
    Table<std::vector<char>> a{{'x', ',', 'y'}, {}};
    index_row(a.fields, {a.contents.data(), a.contents.size()});
    auto b = a;
    a.contents.clear(); // expected-note {{dependency invalidated here}}
    return b.fields[1][0]; // expected-error {{use of invalidated dependency}}
}
char inline_chars() {
    Table<std::string> a{"red,blue", {}};
    index_row(a.fields, a.contents);
    auto b = std::move(a); // expected-note {{dependency invalidated here}}
    return b.fields[1][0]; // expected-error {{use of invalidated dependency}}
}
char released() {
    Table<std::vector<char>> a{{'x', ',', 'y'}, {}};
    index_row(a.fields, {a.contents.data(), a.contents.size()});
    auto b = std::move(a);
    b.contents.clear(); // expected-note {{dependency invalidated here}}
    return b.fields[1][0]; // expected-error {{use of invalidated dependency}}
}
#endif
