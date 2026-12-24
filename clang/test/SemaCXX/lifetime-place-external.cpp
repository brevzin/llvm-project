// Copyright Jump Trading LLC
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -fsyntax-only -verify %s
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -emit-llvm -o - -DCLIENT %s > %t
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -emit-llvm -o - -DSERVER %s >> %t
// RUN: %clang_cc1 -triple x86_64-linux-gnu -std=c++26 -emit-llvm -o - -DLEGACY %s >> %t
// RUN: FileCheck %s < %t

struct [[clang::lifetime_region(data)]] V {
  [[clang::lifetime_checked(trusted, returns_from(this.data))]] int *get();
  [[clang::lifetime_checked(trusted, invalidates(this.data))]] void clear();
};

#ifndef LEGACY
[[clang::lifetime_checked(external, invalidates(v.data))]]
void zap(V& v);
#endif

#ifdef CLIENT
void client(V& v) { zap(v); }
// CHECK: call void @[[TAGGED:_Z3zapB[0-9]+places2_[0-9A-F]+R1V]](
#elif defined(SERVER) || defined(LEGACY)
void zap(V& x) { x.clear(); }
// CHECK: define {{.*}}void @[[TAGGED]](
// CHECK: define {{.*}}void @_Z3zapR1V(
#else
[[clang::lifetime_checked]]
int use() {
  V v;
  int *p = v.get();
  zap(v); // expected-note {{dependency invalidated here}}
  return *p; // expected-error {{use of invalidated dependency}}
}

[[clang::lifetime_checked(external)]] void lie(V&);
void lie(V& x) {
  x.clear(); // expected-error {{invalidation is not covered}}
}
#endif
