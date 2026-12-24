// Copyright Jump Trading LLC
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -DBAD_DECL -verify=decl %s
// RUN: %clang_cc1 -std=c++26 -fsyntax-only -Rlifetime-contract -verify=expected,inspect -verify-ignore-unexpected=remark %s

struct [[clang::owns(data, int, disjoint)]] Page {
  [[clang::lifetime_checked(trusted)]] Page();
  [[clang::lifetime_checked(trusted, copies(this.data, p.data))]] Page(const Page &p);
  [[clang::lifetime_checked(trusted, transfers(p.data, this.data))]] Page(Page &&p);
  [[clang::lifetime_checked(trusted, destroys(this.data))]] void reset();
};
struct [[clang::lifetime_handle]] Link {
  int *p;
  [[clang::lifetime_checked(trusted, returns_from(p.data))]] Link(Page &p);
  [[clang::lifetime_checked(trusted, returns_from(origin(this)))]] int &get();
};
struct [[clang::owns(items, Link, disjoint)]] Chain {
  [[clang::lifetime_checked(trusted, empty(this.items))]] Chain();
  [[clang::lifetime_checked(trusted, copies(this.items, c.items))]] Chain(const Chain &c);
  [[clang::lifetime_checked(trusted, transfers(c.items, this.items))]] Chain(Chain &&c);
  template<class T> using Move = T &&;
  template<class... Args>
  [[clang::lifetime_checked(trusted, constructs(this.items, args...),
                            relocates(this.items, Move), returns_from(this.items))]]
  Link &add(Args &&...args);
  [[clang::lifetime_checked(trusted, returns_from(this.items))]] const Link &first() const;
  [[clang::lifetime_checked(trusted, clears(this.items))]] void clear();
};

#ifdef BAD_DECL
struct [[clang::lifetime_checked(stores(links.unknown, page.data))]] Invalid { // decl-error {{invalid storage invariant}}
  Chain links;
  Page page;
};
#endif

struct [[clang::lifetime_checked(stores(links.items, page.data))]] Index {
  Chain links;
  Page page;
  Link first() const { return links.first(); } // inspect-remark {{inferred lifetime contract for 'first': returns_from(this.page.data)}}
  void add() { links.add(page); } // inspect-remark {{invalidates(this.links.items), stores(this.links.items, this.page.data)}}
  void clear() {
    page.reset(); // temporarily invalid; restored before returning
    links.clear();
  }
  void stale() {
    page.reset(); // expected-note {{dependency invalidated here}}
  } // expected-error {{stored dependency violates the storage invariant}}
  void escape(Page &other, bool early) {
    links.add(other);
    if (early)
      return; // expected-error {{stored dependency violates the storage invariant}}
    links.clear();
  }
  void exposes() {
    page.reset(); // expected-note {{dependency invalidated here}}
    first(); // expected-error {{stored dependency violates the storage invariant}}
    links.clear();
  }
};

namespace [[clang::lifetime_checked]] app {
Link read(const Index &i) { return i.first(); } // inspect-remark {{returns_from(i.page.data)}}
void copy() {
  Index i;
  i.add();
  Index j = i; // expected-error {{stored dependency violates the storage invariant}}
}
void unrelated(Index &i, Page &other) {
  i.links.add(other);
} // expected-error {{stored dependency violates the storage invariant}}
void stale() {
  Index i;
  i.add();
  auto x = read(i);
  i.clear(); // expected-note {{dependency invalidated here}}
  ++x.get(); // expected-error {{use of invalidated dependency}}
}
void tamper(Page &p) {
  Index i;
  i.links.add(p);
  read(i); // expected-error {{stored dependency violates the storage invariant}}
}
} // namespace app
