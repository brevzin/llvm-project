// Copyright Jump Trading LLC
// UNSUPPORTED: c++03, c++11, c++14, c++17

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_cpp_attribute(_Clang::__owns__)
namespace [[clang::lifetime_checked]] app {
using Text = std::vector<char>;
using S = std::string_view;
using Fields = std::vector<S>;

struct [[clang::lifetime_checked(stores(fields.elements, text.elements))]] Row {
  Text text;
  Fields fields;
  S operator[](unsigned i) const { return fields[i]; }
  const S& slot() const { return fields.front(); }
  void unindex() { fields.clear(); }
  void parse(S input) {
    fields.clear();
    text.assign(input.begin(), input.end());
    fields.push_back(S(text.data(), text.size()));
  }
  void wrong(S input) {
    fields.clear();
    fields.push_back(input);
  } // expected-error {{stored dependency violates the storage invariant}}
};

char move() {
  Row a;
  a.parse(std::string("abc"));
  auto b = std::move(a);
  a.text.clear();
  return b[0][0];
}
void copy() {
  Row a;
  a.parse("abc");
  auto b = a; // expected-error {{stored dependency violates the storage invariant}}
  (void)b;
}
Row return_copy(const Row& r) {
  return r; // expected-error {{stored dependency violates the storage invariant}}
}
char drop_index() {
  Row a;
  a.parse("abc");
  auto copy = a[0];
  auto& ref = a.slot();
  a.unindex(); // expected-note {{dependency invalidated here}}
  char good = copy[0];
  return good + ref[0]; // expected-error {{use of invalidated dependency}}
}
char reparse() {
  Row a;
  a.parse("abc");
  auto s = a[0];
  a.parse("def"); // expected-note {{dependency invalidated here}}
  return s[0]; // expected-error {{use of invalidated dependency}}
}
void alias() {
  Row a;
  a.parse("abc");
  a.parse(a[0]); // expected-error {{cannot prove arguments are disjoint}}
}

class [[clang::lifetime_checked(stores(fields.elements, text.elements))]] Rebuilt {
  Text text;
  Fields fields;
  void index() { fields.push_back(S(text.data(), text.size())); }
public:
  explicit Rebuilt(S input) {
    text.assign(input.begin(), input.end());
    index();
  }
  Rebuilt(const Rebuilt& r) : text(r.text) { index(); }
  Rebuilt& operator=(const Rebuilt& r) {
    fields.clear();
    text.assign(r.text.begin(), r.text.end());
    index();
    return *this;
  }
  S first() const { return fields.front(); }
  void clear() { fields.clear(); text.clear(); }
};

char rebuild() {
  Rebuilt a("abc");
  auto b = a;
  Rebuilt c("def");
  c = a;
  a.clear();
  return b.first()[0] + c.first()[0];
}
char overwrite() {
  Rebuilt a("abc"), b("def");
  auto old = b.first();
  b = a; // expected-note {{dependency invalidated here}}
  return old[0]; // expected-error {{use of invalidated dependency}}
}
struct [[clang::lifetime_checked(stores(fields.elements, text.elements))]] Broken {
  Text text;
  Fields fields;
  Broken(const Broken& b) : text(b.text), fields(b.fields) {} // expected-error {{stored dependency violates the storage invariant}}
  void operator=(S s) {
    fields.push_back(s);
  } // expected-error {{stored dependency violates the storage invariant}}
};
} // namespace app
#else
// expected-no-diagnostics
#endif
