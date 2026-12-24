<!-- Copyright Jump Trading LLC -->

# Lifetime experiments you can run

These are examples for this experimental Clang **and its matching libc++**.
They're not claims about stock Clang or about all C++ programs. The application
functions in [split.cpp](split.cpp) and [borrowed.cpp](borrowed.cpp) have no
lifetime annotations. Compile them from the repository root:

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/split.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -fsyntax-only examples/place-sets/borrowed.cpp
```

For the runtime checks and expected diagnostics, run `bash examples/place-sets/check.sh`.
It also tests `count`, `uniq -c` and the examples below.
**The negative cases are compile-only.**

## A minimal annotated vector

[vector.cpp](vector.cpp) is a **compile-only** interface sketch with checked
iterator operations and trusted storage primitives. It uses
`copies(this.elements, init)` for the initializer list,
`copies(this.elements, src.elements)` for the vector and
`copies(this.elements, range)` for `from_range`. The first two on assignment additionally
check possible assignment into existing elements. No constructor needs an
element-type whitelist. What a contract *doesn't* check has to be restricted
instead, using `lifetime_when`: `erase` requires arithmetic elements because it
assigns them, and `from_range` requires a range whose `++` and `==` are known.

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/vector.cpp
```

The clauses don't say whether an element is read as `T&` or `const T&`. The
real implementation dereferences a `T*` even in the copy constructor, whereas
an initializer list has `const` elements ([runtime test](../../libcxx/test/libcxx/containers/sequences/vector/copy-source.pass.cpp)).
A type for which the two select different constructors is rejected.

## Which dependency does this operation need?

[dependencies.cpp](dependencies.cpp) is a header-free example. A `Counter`
depends on two integers. After the temporary limit expires, updating the
value is still fine. Asking whether the counter is full isn't. The checker
infers the constructor mapping and the accessor requirements from the two
pointer fields, with no function annotations.

```sh
build/bin/clang++ -std=c++26 -flifetime-checking -Rlifetime-contract \
    -fsyntax-only examples/place-sets/dependencies.cpp
build/bin/clang++ -std=c++26 -flifetime-checking -DBAD_DEPENDENCY \
    -fsyntax-only examples/place-sets/dependencies.cpp
```

The second command should report `use of invalidated dependency 'limit'`.
For the difference between using a dependency and returning one, see
[the map below](#what-does-rehashing-invalidate).

## What does rehashing invalidate?

[map.cpp](map.cpp) uses the real `std::unordered_map`. An iterator depends on
the `nodes` and on their `order`. A reference to an element depends only on
its node:

```cpp
std::unordered_map<int, int> m{{1, 42}};
auto it = m.find(1);
int& x = it->second;
m.rehash(100);
++x;          // OK
++it->second; // error: use of invalidated dependency 'order'
```

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/map.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -DBAD_MAP -fsyntax-only examples/place-sets/map.cpp
```

The second command should fail. The functions in the example have no
annotations. The checker doesn't know whether `find` succeeded.

With `std::unordered_map<int, std::vector<int>> m`, there is another level:

```cpp
auto it = m.find(1);
auto& v = it->second;
auto& x = v[0];
```

| | `it` | `v` | `x` |
|---|---|---|---|
| `m.rehash(100)` | invalid | OK | OK |
| `v.clear()` | OK | OK | invalid |
| `m.clear()` | invalid | invalid | invalid |

`m[1]` might insert and therefore rehash, so it has the effect of the first
row. That also applies to a helper like `add` in the example, whose inferred
contract is `invalidates(m.order), invalidates(m.nodes.second.elements)`.

`try_emplace` and `insert_or_assign` are different when the key exists:

```cpp
auto& v = m.at(1);
auto& x = v[0];
m.try_emplace(2);
++x;            // OK, though an old iterator is no longer valid
m.insert_or_assign(1, std::vector<int>{});
v.push_back(1); // OK: v is still the same object
++x;            // error
```

The checker doesn't compare keys: `m.insert_or_assign(2, ...)` would also
invalidate `x`. `erase` isn't supported.

## A new vector object needn't have new storage

[owners.cpp](owners.cpp) compares Peter Dimov's `const&` and by-value
parameters. Both functions return `v` or `{}`. Only the by-value version can
pass the parameter's allocation to the result. The parameter itself may have
been copied or moved into. See the inferred summaries, then the two rejected
uses, with:

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/owners.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -DBAD_OWNER -fsyntax-only examples/place-sets/owners.cpp
```

## What survives a move or a temporary pipeline?

- [lazy.cpp](lazy.cpp) returns a real `views::split | views::transform` pipeline.
  `auto token = *split(s).begin()` can outlive the pipeline. `auto it =
  split(s).begin()` cannot. Neither can outlive the source characters.
- [table.cpp](table.cpp) stores views into another member of the same object.
  Moving the table transfers a `vector<char>` allocation. A `string` move
  need not preserve character addresses, even though both versions transfer
  the vector of descriptors. Copying either table leaves the copied views
  dependent on the **original** text. The free `parse` function, by contrast,
  returns a table whose views depend only on its own freshly copied input.
- [checked-table.cpp](checked-table.cpp) puts one storage invariant on the
  class and rebuilds the index in its copy constructor and assignment operator.
  The copies can outlive the original. Try `-Rlifetime-contract`: `operator[]`
  returns `fields[i]` but infers `returns_from(this.contents.elements)`.

To see the failing cases, run these separately; all three should fail:

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking -fsyntax-only -DBAD_LAZY examples/place-sets/lazy.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking -fsyntax-only -DBAD_MOVE examples/place-sets/table.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking -fsyntax-only -DBAD_INVARIANT examples/place-sets/checked-table.cpp
```

## Same constructor, different elements

[ranges.cpp](ranges.cpp) builds a `vector<string_view>` from a `vector<string>`
and from three transformations of it. The constructor's contract is just
`copies(this.elements, range)`. What the elements depend on follows from what the range yields:

```cpp
auto copies = words | std::views::transform([](const std::string& s) { return s; });
std::vector<std::string_view> a(std::from_range, words);  // OK: views of words
std::vector<std::string_view> b(std::from_range, copies); // error: views of temporaries
std::vector<std::string> c(std::from_range, copies);      // OK: owns the new strings
```

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/ranges.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -DBAD_RANGES -fsyntax-only examples/place-sets/ranges.cpp
```

The second command should fail. **Don't run that version.**

## Same loop, different dependencies

`split_as<Part>` appends substrings to a local vector and returns it. Change
only `Part` and the compiler infers two different summaries:

```text
split:      stores(result.elements, input.characters)
split_copy: none
```

Both returned vectors own their slots. Only the first still needs the input
characters. A string literal lasts for the program. A temporary string
supplied at the call site lasts to the end of that full-expression. A local
string in the tokenizer cannot back an escaping result at all.

## The same iterator type can be safe or dangling

```cpp
using V = std::vector<int>;
using View = std::span<const int>;

V v{1, 2, 3};
auto a = std::ranges::find(V{1, 2, 3}, 2);       // std::ranges::dangling
auto b = std::ranges::find(View{v}, 2);           // View::iterator
auto c = std::ranges::find(View{V{1, 2, 3}}, 2); // View::iterator
```

`borrowed_range` answers whether the iterator can outlive the **range object**.
Both spans can disappear. The elements `b` points into still exist, but the
ones `c` points into do not. Dereferencing `c` on the next line is rejected.
Dereferencing the result in the original full-expression works.

## Reproduce the diagnostic comparison

Use each pair of commands separately. The second command in each pair is
expected to fail. The `-w` demonstrates that the new diagnostics are errors.

```sh
cxx=(build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only)
warnings=(-Wall -Wextra -Wdangling-gsl -Wlifetime-safety-all)
"${cxx[@]}" "${warnings[@]}" -DBAD_SPLIT examples/place-sets/split.cpp
"${cxx[@]}" -w -flifetime-checking -DBAD_SPLIT examples/place-sets/split.cpp

"${cxx[@]}" "${warnings[@]}" -DBAD_BORROW examples/place-sets/borrowed.cpp
"${cxx[@]}" -w -flifetime-checking -DBAD_BORROW examples/place-sets/borrowed.cpp
```

| Deliberately invalid case | Warning flags above | Checked mode |
|---|---|---|
| Read a token after clearing the source | silent | invalidated dependency |
| Read a token backed by a temporary string | silent | invalidated dependency |
| Return tokens backed by a local string | silent | stored dependency escapes |
| Use an iterator through a span over a temporary vector | silent | invalidated dependency |
| Use an iterator through a view of a temporary string | silent | invalidated dependency |

These five examples are hand-picked controls, **not** a detection-rate
benchmark. The checker relies on audited library contracts, checks only a
subset of C++, and can reject unsupported but safe code. It does not prove
bounds or that `find` succeeded. See [the design notes](../../ideas/place-sets.md)
for the supported operations and the distinction between checked and trusted
implementations.
