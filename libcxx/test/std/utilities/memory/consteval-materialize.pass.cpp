//===----------------------------------------------------------------------===//
//
// Copyright 2026 Jump Trading, LLC
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

// UNSUPPORTED: c++03 || c++11 || c++14 || c++17 || c++20 || c++23
// ADDITIONAL_COMPILE_FLAGS: -std=c++2d

// P4341: runtime materialization of consteval results (Variant 2b).
// A non-constexpr runtime value initialized from a consteval call with
// surviving comptime allocations is materialized onto the runtime heap via
// ::operator new + copy + pointer patching, gated by hypothetical destruction
// proving leak-freedom. No immutable_if_constexpr is needed, move-only types
// work with guaranteed copy elision, and the real runtime destructor frees the
// memory.

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

// Track global runtime allocations (scalar vs array, normal vs over-aligned)
// to verify: (1) zero leaks, (2) exact new/delete kind matching, and
// (3) exception-safe cleanup if a later allocation throws std::bad_alloc.
namespace alloc_tracker {
int live_scalar = 0;
int live_array = 0;
int live_aligned = 0;
int fail_after = -1;

void* checked_alloc(std::size_t n, std::size_t align, int& counter) {
  if (fail_after == 0)
    throw std::bad_alloc();
  if (fail_after > 0)
    --fail_after;
  void* p = nullptr;
  if (align > alignof(std::max_align_t)) {
    std::size_t rounded = ((n + align - 1) / align) * align;
    p = std::aligned_alloc(align, rounded ? rounded : align);
  } else {
    p = std::malloc(n ? n : 1);
  }
  if (!p)
    throw std::bad_alloc();
  ++counter;
  return p;
}

void checked_free(void* p, int& counter) noexcept {
  if (!p)
    return;
  --counter;
  std::free(p);
}

int total_live() { return live_scalar + live_array + live_aligned; }
} // namespace alloc_tracker

void* operator new(std::size_t n) {
  return alloc_tracker::checked_alloc(n, alignof(std::max_align_t),
                                      alloc_tracker::live_scalar);
}
void operator delete(void* p) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_scalar);
}
void operator delete(void* p, std::size_t) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_scalar);
}
void* operator new[](std::size_t n) {
  return alloc_tracker::checked_alloc(n, alignof(std::max_align_t),
                                      alloc_tracker::live_array);
}
void operator delete[](void* p) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_array);
}
void operator delete[](void* p, std::size_t) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_array);
}
void* operator new(std::size_t n, std::align_val_t al) {
  return alloc_tracker::checked_alloc(n, static_cast<std::size_t>(al),
                                      alloc_tracker::live_aligned);
}
void operator delete(void* p, std::align_val_t) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_aligned);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
  alloc_tracker::checked_free(p, alloc_tracker::live_aligned);
}

consteval std::vector<int> make_vec() {
  std::vector<int> v;
  for (int i = 1; i <= 5; ++i)
    v.push_back(i * 10);
  return v;
}

consteval std::string make_long_str() {
  return "a string long enough to definitely heap allocate";
}

consteval std::string make_sso_str() {
  return "short";
}

consteval std::vector<std::string> make_nested_strings() {
  return {"first long string that definitely allocates on the heap",
          "short",
          "second long string that also definitely allocates on the heap"};
}

consteval std::unique_ptr<int> make_ptr() {
  return std::make_unique<int>(42);
}

// Ex 4 of P4341: ill-formed as constexpr, OK when materialized at runtime!
consteval std::unique_ptr<std::unique_ptr<int>> make_nested_ptr() {
  return std::make_unique<std::unique_ptr<int>>(std::make_unique<int>(7));
}

consteval std::vector<std::unique_ptr<int>> make_vec_ptrs() {
  std::vector<std::unique_ptr<int>> v;
  v.push_back(std::make_unique<int>(100));
  v.push_back(std::make_unique<int>(200));
  return v;
}

// Move-only user type with NO immutable_if_constexpr annotations at all.
struct MoveOnlyBox {
  int* p;
  constexpr explicit MoveOnlyBox(int v) : p(new int(v)) {}
  MoveOnlyBox(MoveOnlyBox const&) = delete;
  MoveOnlyBox& operator=(MoveOnlyBox const&) = delete;
  constexpr MoveOnlyBox(MoveOnlyBox&& o) noexcept : p(o.p) { o.p = nullptr; }
  constexpr ~MoveOnlyBox() { delete p; }
};

consteval MoveOnlyBox make_box(int v) { return MoveOnlyBox(v); }

// Over-aligned allocation tests aligned ::operator new.
struct alignas(64) OverAligned {
  int value;
};

consteval std::unique_ptr<OverAligned> make_aligned() {
  return std::make_unique<OverAligned>(OverAligned{123});
}

// Array new[] (trivially destructible and non-trivially destructible with
// Itanium array cookie).
consteval std::unique_ptr<int[]> make_int_array() {
  return std::unique_ptr<int[]>(new int[3]{11, 22, 33});
}

consteval std::unique_ptr<std::string[]> make_string_array() {
  return std::unique_ptr<std::string[]>(new std::string[2]{
      "first array string long enough to allocate on the heap",
      "second array string long enough to allocate on the heap"});
}

// The same consteval function still works to initialize a constexpr variable
// via P4341 static persistence.
constexpr std::vector<int> static_v = make_vec();
static_assert(static_v.size() == 5);
static_assert(static_v[2] == 30);

// Namespace-scope non-constexpr variable initialized from consteval.
std::vector<int> global_v = make_vec();

int take_vec(std::vector<int> v) {
  v.push_back(999);
  return v.back() + v.front();
}

int main(int, char**) {
  int const baseline_scalar = alloc_tracker::live_scalar;
  assert(baseline_scalar == 1); // global_v's one heap buffer
  assert(alloc_tracker::live_array == 0);
  assert(alloc_tracker::live_aligned == 0);

  auto check_balanced = [&] {
    assert(alloc_tracker::live_scalar == baseline_scalar);
    assert(alloc_tracker::live_array == 0);
    assert(alloc_tracker::live_aligned == 0);
  };

  // Basic vector: mutate, grow (reallocate), and destroy at runtime.
  {
    std::vector<int> v = make_vec();
    assert(v.size() == 5);
    assert(v[0] == 10 && v[4] == 50);
    v[1] = 25;
    for (int i = 0; i < 100; ++i)
      v.push_back(i);
    assert(v.size() == 105);
    assert(v[1] == 25 && v.back() == 99);
  }
  check_balanced();

  // Long heap string and SSO string.
  {
    std::string s = make_long_str();
    assert(s == "a string long enough to definitely heap allocate");
    s += "!";
    assert(s.back() == '!');

    std::string sso = make_sso_str();
    assert(sso == "short");
  }
  check_balanced();

  // Nested allocations: vector<string>.
  {
    std::vector<std::string> vs = make_nested_strings();
    assert(vs.size() == 3);
    assert(vs[0] == "first long string that definitely allocates on the heap");
    assert(vs[1] == "short");
    assert(vs[2] == "second long string that also definitely allocates on the heap");
    vs[0] += " [mutated]";
    vs.push_back("extra");
    assert(vs.size() == 4);
  }
  check_balanced();

  // Move-only unique_ptr<int> and nested unique_ptr<unique_ptr<int>> (Ex 4).
  {
    auto p = make_ptr();
    assert(*p == 42);
    *p = 99;
    assert(*p == 99);

    auto pp = make_nested_ptr();
    assert(**pp == 7);
    **pp = 77;
    assert(**pp == 77);
    *pp = std::make_unique<int>(88);
    assert(**pp == 88);
  }
  check_balanced();

  // Exception safety: fail on the 2nd allocation of make_nested_ptr() and
  // verify the 1st allocation is freed cleanly.
  {
    bool caught = false;
    alloc_tracker::fail_after = 1;
    try {
      auto pp = make_nested_ptr();
      (void)pp;
    } catch (std::bad_alloc const&) {
      caught = true;
    }
    alloc_tracker::fail_after = -1;
    assert(caught);
  }
  check_balanced();

  // vector<unique_ptr<int>>.
  {
    auto vp = make_vec_ptrs();
    assert(vp.size() == 2);
    assert(*vp[0] == 100 && *vp[1] == 200);
    *vp[0] = 111;
    vp.push_back(std::make_unique<int>(300));
    assert(*vp[0] == 111 && *vp[2] == 300);
  }
  check_balanced();

  // Custom move-only type without immutable_if_constexpr (proves copy elision).
  {
    MoveOnlyBox b = make_box(55);
    assert(*b.p == 55);
    *b.p = 66;
    assert(*b.p == 66);
  }
  check_balanced();

  // Over-aligned allocation.
  {
    auto a = make_aligned();
    assert(a->value == 123);
    assert(reinterpret_cast<std::uintptr_t>(a.get()) % 64 == 0);
    a->value = 456;
    assert(a->value == 456);
  }
  check_balanced();

  // Array new[] (with and without array cookie).
  {
    auto ia = make_int_array();
    assert(ia[0] == 11 && ia[1] == 22 && ia[2] == 33);
    ia[1] = 222;
    assert(ia[1] == 222);

    auto sa = make_string_array();
    assert(sa[0] == "first array string long enough to allocate on the heap");
    assert(sa[1] == "second array string long enough to allocate on the heap");
    sa[0] += "!";
    assert(sa[0].back() == '!');
  }
  check_balanced();

  // Global non-constexpr variable.
  assert(global_v.size() == 5 && global_v[0] == 10);
  global_v.push_back(60);
  assert(global_v.size() == 6 && global_v.back() == 60);
  check_balanced();

  // Temporaries & by-value argument passing.
  assert(make_vec().size() == 5);
  assert(take_vec(make_vec()) == 1009);
  check_balanced();

  // Static constexpr variable unaffected.
  assert(static_v[0] == 10 && static_v[4] == 50);
  check_balanced();

  return 0;
}
