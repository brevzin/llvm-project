<!-- Copyright Jump Trading LLC -->

# Place sets for C++: design and prototype

This fork contains an **opt-in prototype** of temporal lifetime checking for C++,
not a verified safe dialect.

* [Contract vocabulary](#contract-vocabulary) ·
  [How the model works](#how-the-model-works) ·
  [What the prototype handles today](#what-the-prototype-handles-today) ·
  [Open questions & boundaries](#boundaries-and-open-questions)
* Companion notes:
  [Runnable examples](../examples/place-sets/README.md) ·
  [Comparison with P1179R1](place-sets-vs-p1179.md) ·
  [Effect polymorphism](place-sets-effects.md) ·
  [Class invariants](place-sets-invariants.md) ·
  [Pre-implementation reviews](place-sets-review.md)

---

## 1. The problem and core mental model

Let `V` be `std::vector<int>`. For a nonempty `V v`, we want to keep writing
idiomatic C++:

```cpp
auto i = v.begin();
auto j = i;
std::fill(i, v.end(), 42);
*j = 0;       // fine, even if fill wrote this very int
v.clear();    // fine, even though i and j are still in scope
```

Adding `++j;` at the end must be a compile-time error. Hiding `clear()` behind a
separately compiled function and then using `j` must also be an error.
Conversely, for `vector<int>`, no amount of writing through `i` should
invalidate `j`. No special iterator-pair wrapper, no change to `auto`, no
runtime borrow counter, and no requirement that two mutable references cannot
alias.

**Target guarantee:** checked, single-threaded code cannot use a dependency
after its target object has died or its storage region generation has been
invalidated (assuming valid entry arguments, sound trusted primitives, and no
unrelated UB). The guarantee covers implicit uses (such as destructors) and
calls out of the current function. It is acceptable to lose precision and reject
a safe program; it is not acceptable to lose track of a dependency and accept an
unsafe one. This is a **temporal** guarantee: it does not prove bounds or catch
`*v.end()`.

### Four distinct concepts

A **dependency** (also called a loan or borrow) records what must remain valid
for a particular use; it does not reserve storage or grant exclusive access. A
**place** is a compile-time name for an object or part of one. Keep four facts
distinct:

| Concept | Example | What it tells us |
|---|---|---|
| **Owned region** | `elements` on `V`, instantiated as `a.elements` | Logical storage an owner can invalidate independently of itself. Need not live physically inside `a`. |
| **Place set** | `{a.elements, b.elements}` | The set of possible sources of **one** dependency (e.g. `p = c ? &x : &y` has `{x, y}`). Using `*p` requires *every* alternative to be live. |
| **Generation** | `a.elements` before vs. after `clear()` | Which dependencies have expired. Reusing storage does not revive them. |
| **Sequence identity** | `r.begin()` and `r.end()` from one stable `V& r` | Proof that two positions belong to the *same* sequence, even when `r` could denote either of two vectors. |

Declare **regions**, not sets: a region groups all elements of a known owner,
while a place set represents uncertainty across owners or paths.

### Try it in this fork

Build Clang and libc++ (`cd build && ./ninja.sh clang && ./ninja.sh cxx runtimes-test-depends`),
then run from the repository root:

```sh
# Build and run the example programs and verify expected diagnostics.
bash examples/place-sets/check.sh

# Run the header-free language tests.
(cd build && ./bin/llvm-lit -sv ../clang/test/SemaCXX/lifetime-place-*.cpp)

# Inspect inferred contracts on any file.
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/split.cpp

# Run the annotated control corpus (expect diagnostics on the 16 negative cases).
build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only \
    -DCHECK_PLACES -Wno-dangling-gsl ideas/place-sets.cpp
```

---

## 2. Contract vocabulary

Every contract clause falls into one of four semantic categories—plus boundary
modes and library delegation primitives for container/range internals.

| Category | Question | Clauses |
|---|---|---|
| **Representation** | What does a value own or depend on? | `owns`, `depends_on`, `points_into`, `sequence`, `region_alias`, `lifetime_handle`, `lifetime_region` |
| **Preconditions** | What must the caller establish? | `uses`, `disjoint`, `same_sequence`, *(inferred: `survives`)* |
| **Effects** | What may the operation invalidate? | `invalidates`, `destroys` |
| **Postconditions** | What relationships hold on normal return? | `returns_from`, `copies`, `transfers`, `exchanges`, `clears`, `empty`, `stores`, `rebinds`, *(inferred: `storage`, `reads`, `slot`)* |
| **Modes & delegation** | How is the body checked or delegated? | `lifetime_checked`, `trusted`, `effects_of`, `infer`, `external`, `lifetime_when`, `constructs`, `assigns`, `relocates`, `one_of`, `writes`, `invokes`, `invokes_one`, `observes`, `maps`, `yields`, `bound`, `partial`, `compose` |

> **Spelling note:** Contracts are parsed as a small grammar of place paths,
> **not** C++ expressions—no overloads or conversions run inside a contract,
> and parameter names are normalized by index across redeclarations. Inside
> `[[clang::lifetime_checked(...)]]`, clauses are comma-separated (with
> macro-safe `__keyword__` spellings permitted in system headers). Common
> clauses also have standalone attribute spellings: `[[clang::returns_from(...)]]`,
> `[[clang::uses(...)]]`, `[[clang::invalidates(...)]]`, `[[clang::destroys(...)]]`,
> `[[clang::disjoint(...)]]`, and `[[clang::same_sequence(...)]]`. Every other
> clause, including `stores`, is only valid inside `lifetime_checked(...)`.

### Representation

* **`owns(elements, T[, disjoint])`** (on a class) declares a typed region of
  `T` objects owned by the class. A pack pattern `owns(alternatives, Ts...)`
  declares one indexed region per type (`alternatives[0]`, `alternatives[1]`,
  ...). Optional `disjoint` states that the storage lives in a separate
  allocation that can outlive shallow relocation of the owner object (it does
  *not* by itself promise that moving transfers it).
* **`depends_on(nodes, order)`** (on a class) declares named, independent
  dependencies carried by a handle/view value. Each component has its own place
  set, validity, and sequence identity. Names are erased—they are not C++
  template arguments and do not affect types, overloads, or ABI.
* **`points_into(region_or_dep)`** (on a pointer field) links a representation
  pointer to an owned region or a named dependency so the checker can verify
  member bodies directly instead of trusting them.
* **`sequence(order)`** (on a class) selects which named dependency carries
  sequence identity for generic iterator-pair comparisons when a handle has
  multiple dependencies. A single-dependency handle needs no selector.
* **`region_alias(public_name, member.region)`** (on a class) exposes a public
  region name backed by a member's region. Invalidating either path invalidates
  the same dependencies; an alias creates no extra destruction obligation.
* **`lifetime_handle([cond])`** (on a class) marks a single-dependency handle
  or view type (optional constant condition `cond` restricts checked support to
  audited template specializations).
* **`lifetime_region(name[, cond])`** (on a class) declares an untyped logical
  region (legacy form for non-typed domains; invalidation conservatively retires
  all descendants).

### Preconditions

* **`uses(this.elements)`** requires the named dependency to be live for this
  operation. An explicit interface requires *all* dependencies of an input by
  default; a narrower `uses(...)` is verified against the body.
* **`disjoint(x, v.elements)`** requires the ownership subtrees of `x` and
  `v.elements` not to overlap (including owned storage and subobjects, not just
  byte ranges). It does not forbid other mutable aliases.
* **`same_sequence(first, last)`** requires both positions to belong to the same
  sequence (comparing the selected `sequence` dependency for multi-dependency
  handles). Does not prove ordering, reachability, or bounds.
* **`survives(x, invalidates(v.elements))`** *(inferred inspection notation,
  not a writable attribute)* requires `x` to remain valid across that specific
  kill. Strictly weaker than `disjoint`: `v` itself survives
  `destroys(v.elements)`, and `rows[0][0]` survives `invalidates(rows.elements)`
  on `vector<vector<int>>` even though neither pair is disjoint.

### Effects

* **`invalidates(r)`** permits retiring the current generation of `r` (e.g.
  relocation). Independently allocated (`disjoint`) descendants can survive when
  the relocation transfers them, as when growing `vector<vector<int>>` transfers
  the inner buffers.
* **`destroys(r)`** permits retiring `r` and **all** of its owned descendants,
  including `disjoint` ones, and requires a destruction contract on the element
  type. Neither effect promises that invalidation occurs on every path; both
  are upper bounds across all paths (including exceptions).

### Postconditions

* **`returns_from(p, ...)`** bounds the possible sources of the returned
  dependency (uniform spelling in standalone attributes, inside
  `lifetime_checked(...)`, and in `-Rlifetime-contract` remarks). Accepts
  multiple comma-separated sources (`returns_from(x, y)`), named component
  mappings (`returns_from(nodes = this.nodes, order = this)`), or a same-type
  handle shorthand (`returns_from(first)` preserves all components of `first`).
* **`copies(this.elements, src)`** says every new element in `this.elements` is
  constructed from an element of `src` (a braced `initializer_list`, another
  owner's region, or a range). The checker resolves and checks the actual
  element constructors/assignments (and rejects types whose copy behavior
  differs between `T&` and `const T&`).
* **`transfers(src.elements, this.elements)`** / **`exchanges(other.elements, this.elements)`**
  promises that a move transfers an existing `disjoint` allocation to the new
  owner (or a swap exchanges both simultaneously), renaming live dependencies to
  follow the allocation without reviving expired ones. Inferred contracts report
  transfers as **`storage(a.elements -> a.elements | b.elements)`** (or
  `... | destroyed`).
* **`clears(r)`** / **`empty(r)`** are **must-effects**: `clears(r)` guarantees
  every entry present on arrival is gone on every normal exit; `empty(r)`
  guarantees a newly constructed region starts empty.
* **`stores(out.elements, s.characters)`** on a **function** says entries left
  in `out.elements` on normal exit may depend on `s.characters`. On a **class**,
  `stores(fields.elements, contents.elements)` declares a **representation
  invariant** restricting *all* entries of `fields.elements` at checked
  boundaries (see [place-sets-invariants.md](place-sets-invariants.md)).
* **`rebinds(out, origin(src))`** guarantees every normal exit rebinds handle
  slot `out` to `src`'s incoming origin.
* **`reads(v.elements[*])`** / **`reads(v.elements[all])`** / **`slot(v.elements)`**
  *(inferred inspection notation)* report reading stored handle payloads from
  incoming container `v` (`*` for element access, `all` for a whole-container
  copy snapshot) and returning a reference to a descriptor slot inside
  `v.elements` respectively.

### Why both `uses` and `returns_from`?

| Operation | Must be live to call (`uses`) | Returned reference needs afterward (`returns_from`) |
|---|---|---|
| Filter iterator dereference | `elements` | `elements` |
| [`unordered_map`](../examples/place-sets/map.cpp) iterator dereference | `nodes` and `order` | `nodes` |

Rehashing invalidates `order`, so you cannot dereference or advance an old
iterator afterward—yet a reference obtained *before* rehashing remains valid.
`uses` answers what must be live **now** to perform the operation;
`returns_from` answers what must stay alive **afterward** to use the result.
Visible definitions infer both automatically.

### Place paths, origins, and wildcards

* **`x`** names the referent of a reference parameter `x`, or the object itself
  for a value parameter; **`this`** names the implicit receiver object (not a
  pointer).
* **`p.a`** names field `a` of `p`; **`v.elements`** names owned region
  `elements` of `v`; paths chain arbitrarily (`this.data.elements`,
  `v.alternatives[1].elements`).
* **`origin(h)`** is contract-level dereference for a single-dependency handle
  `h` (pointer, iterator, `span`, `string_view`): it names the place set and
  sequence identity carried by `h`'s *value on entry*, distinct from `h`'s own
  storage slot. For multi-dependency handles, name the component directly:
  `it.nodes` or `it.order`. (On the right of a named binding such as
  `returns_from(elements = this.elements, parent = this)`, `this.elements` is
  the receiver's dependency and `this` is the receiver object itself.)
* **`p.any`** is a terminal return-source wildcard covering `p`, its subobjects,
  and its owned descendants (never arbitrary stored pointers). It provides a
  declaration-stable default for explicit contracts even on forward-declared
  records (`struct B;`), without granting sequence identity between independent
  calls.

### Boundary modes and delegation primitives

* **Opt-in & inference:** `-flifetime-checking` checks all non-system C++
  definitions in a TU; `[[clang::lifetime_checked]]` on a **namespace or class**
  opts in its visible definitions to inference. A bare
  `[[clang::lifetime_checked]]` on a **function** declares a *fixed* contract
  (no external invalidation, default return sources)—it does not infer extra
  effects. Use `-Rlifetime-contract` to inspect inferred contracts.
* **`trusted`:** imports a contract without checking the body (used for small
  low-level storage and C I/O boundaries; never grants trust to arbitrary user
  constructors or callbacks invoked by that primitive).
* **`effects_of`:** on a single-call forwarding wrapper taking reference
  parameters (such as `vector::push_back` forwarding to `emplace_back`),
  projects the exact resolved contract of the callee without repeating it.
* **`infer`:** on a header function template, opts it into on-demand inference
  when called from checked code without affecting unchecked callers.
* **`external`:** opts a non-template free function into separate compilation
  (Itanium C++ ABI). Clang encodes the canonical return type, parameter names,
  and tokenized contract into an ABI tag (`places2_...`) on the mangled symbol,
  so a checked client cannot silently link against an unchecked or mismatched
  provider.
* **`lifetime_when(cond)`:** restricts a template method's checked contract to
  specializations satisfying constant expression `cond` (e.g. default allocator)
  without removing the overload for unchecked code. A condition that can't be
  evaluated is false. Currently that includes variable templates, so write
  `trait<T>::value`, not `trait_v<T>`.
* **Container & range delegation (used in libc++):**
  `constructs(region, args...)`, `assigns(region, arg)`,
  `relocates(region, PolicyAlias)`, `one_of((arm1), (arm2))`, `writes(out, in)`, `invokes(cb, origin(i))`,
  `invokes_one(fn, self.alternatives...)`, `observes(range, pred)`,
  `maps(range, fn)`, `yields(this[, ArgAlias])`, `bound(this)`, `partial()`,
  `compose()`.

**`constructs`** and **`assigns`** name an element of the receiver, or a field
of one: `constructs(this.nodes.second, args...)`. A trailing pack is bound as a
unit, and a parameter that isn't listed has to be a scalar. The checker resolves
the actual constructor or assignment and applies its contract. That code runs in
the middle of the container's operation, so it can't invalidate the container or
any of its regions.

**`one_of((arm1), (arm2))`** says that exactly one outcome happens. An operation
that might do nothing needs an empty one: `one_of((), (constructs(...)))`. The
effects of every outcome are possible, but a guarantee such as `clears` only
holds if all of them make it.

---

## 3. How the model works

### Order matters: `before` vs. `after`

```cpp
using V = std::vector<int>;

int before(V& v, int const& x) { int r = x; v.clear(); return r; }
int after (V& v, int const& x) { v.clear(); return x; }
```

* `before(v, v[0])` is valid for nonempty `v`. Banning overlapping arguments at
  every call (exclusive `&mut`) loses `before(v, v[0])` as well as
  `v.push_back(v.front())`.
* Pretending distinct parameter names cannot alias wrongly accepts
  `after(v, v[0])`.
* Inside a checked scope, the compiler infers:
  ```text
  before: destroys(v.elements)
  after:  destroys(v.elements), survives(x, destroys(v.elements))
  ```
* If `after` instead has an **explicit** fixed contract, it must either read `x`
  before `v.clear()` or declare `[[clang::disjoint(x, v.elements), clang::destroys(v.elements)]]`;
  otherwise the *definition itself* fails to compile.

Two different proof obligations govern aliasing:
1. **When checking a body**, distinct parameters **may** alias—a kill must
   account for every possible overlap (either rejecting the use or exporting a
   `survives` obligation).
2. **When validating a declared summary**, the declared effect **must** cover
   the actual kill:
   ```cpp
   [[clang::invalidates(a.elements)]]
   void wrong(V& a, V& b) { b.clear(); } // error: a and b could be distinct
   ```
   The same applies to `returns_from(x)`: possible aliasing does not justify
   returning `y`.

### Iterator pairs need sequence identity, not just equal place sets

```cpp
auto first = c ? a.begin() : b.begin();
auto last  = c ? b.end()   : a.end();
std::fill(first, last, 0);        // error: cannot prove arguments belong to the same sequence

V& r = c ? a : b;
std::fill(r.begin(), r.end(), 0); // OK
```

All four iterators have the exact same place set `{a.elements, b.elements}` and
are temporally live. The checker answers two separate questions:
1. **May this kill invalidate me?** Union possible sources at joins; clearing
   either `a` or `b` invalidates any of these iterators.
2. **Must these belong to the same sequence?** Track a symbolic identity for a
   stable selection (`r`), preserved by copies, increments, and multi-source
   returns that share it (`std::find`), and intersected (dropped if unequal) at
   control-flow joins and loop back-edges.

### What the checker maintains

At every program point, every actual runtime dependency of every tracked handle
must be covered by its abstract state; if any possible dependency has expired,
the state records `invalid`.

| Operation | Transfer / proof obligation |
|---|---|
| **Borrow** | Require source alive; record root, projected path, owning ancestors, and sequence identity. |
| **Use / copy / project / compare / return** | Require needed dependencies valid; propagate dependencies and sequence identity through implicit conversions and temporaries. |
| **Invalidate / destroy `P`** | Mark every live dependency that may depend on `P` (or its descendants, respecting `disjoint` on shallow `invalidates`) invalid—accounting for aliases, not just syntactic prefixes. Never kill the owner when only its interior dies. |
| **Overwrite a handle slot** | Strongly replace facts only for a definitely identified slot; otherwise weakly update or reject. Old copies keep their invalid state. |
| **Branch / loop** | Union possible sources and invalid bits, intersect sequence equalities, and iterate loops to a fixed point. Reissuing a loan at the same statement never revives older copies. |
| **End of lifetime** | Retire the object and owned descendants in C++ destruction order, including full-expression temporaries, unbraced block scopes, and checked destructors. |
| **Call** | Check argument validity and preconditions, apply all possible effects, then install post-call results. Unchecked / unmodeled targets fail closed. |

References to handle **slots** are tracked separately from the handle's current
value:

```cpp
auto i = a.begin();
auto const& r = i; // r names slot i, not a snapshot of a.elements
i = b.begin();
b.clear();
return *r;         // error; clearing a instead is fine
```

### Adversarial cases the model must reject

* **Lying wrappers:** `[[clang::lifetime_checked]] void zap(V& v) { v.clear(); }`
  fails in its definition even if uncalled.
* **Hidden storage:** storing a local's address into an out-parameter, global,
  or escaping container/closure violates escape checking.
* **Reentrancy:** `std::for_each(v.begin(), v.end(), [&](int&){ v.clear(); })`
  fails *inside the loop* (`++__first`), not merely after `for_each` returns.
* **Implicit uses:** a local destructor reading a dead borrow, or an unsequenced
  argument order that invalidates a sibling argument.
* **Untracked operations:** raw `new`/`delete`, casts, unions, placement new,
  unmodeled indirect/virtual calls, and unannotated external declarations fail
  closed rather than being assumed harmless.

---

## 4. What the prototype handles today

[The checker](../clang/lib/Sema/SemaPlaceSets.cpp) runs at translation-unit end
(after pending template instantiations) on structured Clang ASTs. No container
or iterator type is hardcoded by name in Clang—all standard library knowledge
comes from contracts in the matching libc++ headers.

### Verified handles and custom owners

Single-pointer handles (`__wrap_iter`, `span::data`, `back_insert_iterator::operator=`,
or user types with `[[clang::lifetime_handle]]` / `[[clang::depends_on]]`) have
their **bodies verified**, not `trusted`. Only low-level allocation and storage
mutation primitives remain `trusted`. See
[`examples/place-sets/vector.cpp`](../examples/place-sets/vector.cpp) for a
standalone, macro-free view of the `vector` contracts, and
[`clang/test/SemaCXX/lifetime-place-handles.cpp`](../clang/test/SemaCXX/lifetime-place-handles.cpp)
and [`lifetime-place-ownership.cpp`](../clang/test/SemaCXX/lifetime-place-ownership.cpp)
for header-free owners.

### Destruction, relocation, moves, and storage flow

* **Construction before relocation:** `vector::emplace_back` (and `push_back`
  via `effects_of`) checks `constructs` *before* `relocates`, using
  libc++'s actual `__relocation_source_t<T>` alias (`move_if_noexcept` with
  exceptions, `T&&` otherwise). Thus `v.push_back(v[0])` succeeds while old
  references into `v` do not survive the call.
* **Nested containers (`invalidates` vs. `destroys`):** Growing
  `vector<vector<int>>` transfers each inner vector's `disjoint` buffer, so
  `v[0][0]` survives `reserve()` (while `v[0]` dies and `clear()` kills both).
  Growing `vector<string>` retires `v[0][0]` too because `string::characters` is
  *not* `disjoint` (SSO); moving the outer `vector<string>` transfers the outer
  buffer without moving any string, so `v[0][0]` survives.
* **Moves, swaps, and conditional storage flow:** `transfers` and `exchanges`
  rename live loans to follow moved/swapped allocations. Across branches,
  inferred `storage(a.elements -> a.elements | b.elements)` tracks all possible
  owners on exit—and for by-value owner parameters and returns (`owners.cpp`),
  distinguishes `storage(v.elements -> result.elements | destroyed)` from
  `storage(v.elements -> result.elements | v.elements)`.

### Ownership packs and `std::variant`

`std::variant<Ts...>` declares `[[clang::owns(alternatives, Ts...)]]`:
* `emplace<I>(args...)` checks `destroys(this.alternatives...)` **before**
  `constructs(this.alternatives[I], args...)`, catching `v.emplace<0>(w[0])`
  (forwarding a dangling `int&`) while accepting `v.emplace<0>(int(w[0]))`.
* Direct assignment `operator=(Arg&&)` uses `one_of` to model both in-place
  assignment (`assigns(this.alternatives[I], arg)`) and alternative replacement
  (`destroys(others(this.alternatives[I])), constructs(...)`), so `v = 5`
  destroys only `alternatives[1]` and `v = vector<int>{}` destroys only
  `alternatives[0]` and `alternatives[1].elements`.
* `v.visit(fn)` uses `invokes_one(fn, self.alternatives...)` to check every arm
  of the closed dispatch and join their effects—catching Peter Dimov's
  captureless visitor (`visit_and_inc(v, w[0])`) while accepting
  `visit_and_inc(v, n)`.

### Containers of borrows, self-referential tables, and class invariants

* **Two-layer lifetimes:** In `vector<string_view>`, a reference `views[0]`
  depends on both the slot (`views.elements`) and the payload
  (`text.characters`). Copying the view or reading `views[0][0]` drops the slot
  dependency.
* **Collection-wide stored place set:** A container of handles tracks the union
  of all stored handle dependencies (`empty` on default construction, `clears`
  on `clear()`). Writing through `views[i] = b` merges `b`'s dependency into
  the collection and invalidates saved slot references. Heterogeneous lifetimes
  accessed by static position belong in distinct struct/pair fields rather than
  a dynamically sized vector.
* **Across calls:** Functions infer `stores`, `reads` (including `[all]` for
  whole-container copies `clone`/`overwrite`), `slot`, and `clears`. One
  unannotated template `split_as<Part>` infers
  `stores(result.elements, input.characters)` for `Part = string_view` and no
  external dependency for `Part = string` (`split.cpp`).
* **Self-referential tables and checked invariants:** Moving a
  `struct Table { Storage contents; vector<string_view> fields; }` applies
  memberwise moves in declaration order—succeeding for `vector<char>` and
  failing for `std::string` (`table.cpp`). Copying a plain table leaves copied
  views borrowing the *original* storage. Adding a class-level
  `[[clang::lifetime_checked(stores(fields.elements, contents.elements))]]`
  enforces the invariant at every checked boundary (`checked-table.cpp`),
  rejecting memberwise copy and letting `operator[]` infer
  `returns_from(this.contents.elements)`.

### Named dependencies, borrowed ranges, and lazy pipelines

* **Named dependencies:** `depends_on` + `points_into` + `sequence` let handles
  carry independent dependencies with named diagnostics
  (`use of invalidated dependency 'limit'` in `dependencies.cpp`, and
  `'order'` for an `unordered_map` iterator used after rehashing).
* **Borrowed ranges:** `std::ranges::find` on `span{v}` vs. `span{V{1, 2, 3}}`
  tracks the storage *behind* the view (`borrowed.cpp`), catching delayed use of
  an iterator into a temporary vector even though `span` is a `borrowed_range`.
* **Lazy range adaptors:** `views::filter`, `views::transform`, `views::split`,
  and `views::all` (`ref_view`) use named dependencies (`elements` / `characters`
  plus `parent`) and `observes`/`maps`/`yields`/`compose`. Dereferencing a
  `filter_view` or `split_view` iterator needs only the underlying elements,
  while incrementing still needs the live parent (`lazy.cpp`).
* **Constructing from ranges:** `vector(std::from_range, r)` uses
  `copies(this.elements, range)`, evaluating what `*r.begin()` actually yields—including
  evaluating a lazy `transform` lambda at the read—so
  `vector<string_view>(from_range, words | transform([](const string& s){ return s; }))`
  is rejected as storing views of temporaries (`ranges.cpp`).

### Node-based containers: `std::unordered_map`

The map owns two regions, and its iterators depend on both:

```cpp
class [[clang::owns(nodes, pair<const K, T>, disjoint),
        clang::owns(order, void*, disjoint)]] unordered_map;
class [[clang::depends_on(nodes, order), clang::sequence(order)]] iterator;
```

| Operation | Contract | Old iterators | Old `it->second` |
|---|---|---|---|
| `find`, `begin`, `end` | `returns_from(nodes = this.nodes, order = this.order)` | valid | valid |
| `at` | `returns_from(this.nodes.second)` | valid | valid |
| `m[k]` | `one_of((), (invalidates(this.order), constructs(this.nodes.second))), returns_from(this.nodes.second)` | **invalid** | valid |
| `rehash`, `reserve` | `invalidates(this.order)` | **invalid** | valid |
| `try_emplace` | `one_of((), (invalidates(this.order), constructs(this.nodes.second, args...)))`, and returns a position | **invalid** | valid |
| `insert_or_assign` | `one_of((assigns(this.nodes.second, v)), (invalidates(this.order), constructs(this.nodes.second, v)))`, and returns a position | **invalid** | valid, but see below |
| `clear` | `destroys(this.nodes, this.order)` | **invalid** | **invalid** |

* Dereferencing an iterator needs both dependencies, but the reference keeps
  only `nodes` (`returns_from(this.nodes)`), so it survives a rehash.
* **Nested owners:** for `unordered_map<int, vector<int>>`, `auto& v = it->second`
  is `m.nodes.second` and `v[0]` is `m.nodes.second.elements`. So rehashing
  affects neither, `v.clear()` affects only the latter, and `m.clear()`
  affects both. Helpers infer this too:
  `add(m, k, n) { m[k].push_back(n); }` has the contract
  `invalidates(m.order), invalidates(m.nodes.second.elements)`.
* `m[k]`, `try_emplace` and `insert_or_assign` might insert, and might rehash.
  The checker accounts for both but proves neither: it doesn't compare keys or
  know whether `find` succeeded. The mapped type's selected constructor and
  assignment are checked.
* **Construction is conditional.** If the key exists, `try_emplace` doesn't run
  the constructor. A constructor taking `Views& v` could call `v.clear()`, but
  after `m.try_emplace(1, v)` the old views might still be there. That's what
  the empty outcome is for. `insert_or_assign` always runs one of two
  operations, so it doesn't have one.
* **Assignment keeps the object, not its contents.** After
  `m.insert_or_assign(1, vector<int>{})`, `v` is still valid and `v[0]` isn't.
  That follows from `vector`'s own move assignment; the map just says
  `assigns`. The new value can be for any key, so this applies to every vector
  in the map.
* **`pair<iterator, bool>`** has no annotation. A returned record with a single
  handle and otherwise just scalars carries that handle's dependencies, so
  `returns_from(nodes = this.nodes, order = this.order)` describes `r.first`,
  and `r.second` depends on nothing. Structured bindings aren't supported, nor
  is returning such a record from a checked function.
* A lookup never depends on its key: `m.find(int(1))` is fine.
* There is nothing about maps in Clang. `p->x` through a checked `operator->`
  means `(*p).x`; the pointer itself can't be stored.
* `order`'s element type is not part of the interface. It has to be some type
  whose destruction is trivial.
* A mapped type can be a scalar, an owner, or a plain record of scalars.
  Mapped *borrows*, such as `string_view`, are rejected.
* These contracts are conditional (`lifetime_when`) on an integral key with
  `std::hash`, `std::equal_to` and `std::allocator`, so no user code can run
  during a lookup or a rehash. Other specializations work as usual in
  unchecked code, and are rejected in checked code.

### Classic algorithms, callbacks, and copying

* **Algorithms:** `std::fill`, `std::count`, `std::find`, `std::equal`,
  `std::copy`, `std::for_each`, and `std::transform` check sequence pairing,
  output writes (`writes(out, first)` projecting `*out = *first` through
  `back_insert_iterator` to `push_back`), and repeated callback effects with
  per-value symbolic capture bindings (reporting the exact loop increment inside
  libc++ on reentrant invalidation).
* **Copying:** `copies(this.elements, src.elements)` / `copies(this.elements, init)` on `vector` copy
  construction and copy assignment checks the actual element constructors and
  assignments (both `const T&` and `T&` must select the same overload for
  container copies), replacing arithmetic whitelists.

### Runnable examples and test suites

| Example / suite | What it exercises |
|---|---|
| [`examples/place-sets/count.cpp`](../examples/place-sets/count.cpp), [`uniq.cpp`](../examples/place-sets/uniq.cpp) | Two real CLI programs (line counter and streaming `uniq -c`); zero annotations on core logic, small `trusted` stdio adapters. |
| [`examples/place-sets/split.cpp`](../examples/place-sets/split.cpp), [`lazy.cpp`](../examples/place-sets/lazy.cpp) | Eager `split_as<Part>` tokenizer and lazy `views::split \| views::transform` pipeline. |
| [`examples/place-sets/borrowed.cpp`](../examples/place-sets/borrowed.cpp), [`ranges.cpp`](../examples/place-sets/ranges.cpp) | `ranges::find` over temporary-backed `span`/`string_view`, and `vector(from_range, r)` over lazy transforms. |
| [`examples/place-sets/table.cpp`](../examples/place-sets/table.cpp), [`checked-table.cpp`](../examples/place-sets/checked-table.cpp) | Self-referential tables across moves/copies and class-level `stores` invariants. |
| [`examples/place-sets/owners.cpp`](../examples/place-sets/owners.cpp), [`dependencies.cpp`](../examples/place-sets/dependencies.cpp) | By-value owner storage flows (`owners.cpp`) and multi-dependency handles (`dependencies.cpp`). |
| [`examples/place-sets/map.cpp`](../examples/place-sets/map.cpp) | What survives rehashing, insertion, assignment and clearing in a real `unordered_map`: iterators, mapped vectors and their elements. |
| [`examples/place-sets/vector.cpp`](../examples/place-sets/vector.cpp) | Standalone compile-only sketch of `vector` contracts without libc++ macros. |
| `clang/test/SemaCXX/lifetime-place-*.cpp` | 29 header-free language tests covering every contract clause and inference rule. |
| `libcxx/test/libcxx/**/lifetime-*.verify.cpp` | 24 libc++ verification tests across `vector`, `unordered_map`, `variant`, `algorithms`, and `ranges`. |

---

## 5. Prior art and influences

* **Carbon:** [Proposal #8118](https://github.com/carbon-language/carbon-lang/blob/afe180dbe19144f62bf1e66296c147013de15d84/proposals/p008118-memory-safety-intro.md)
  and its [temporal safety design](https://github.com/carbon-language/carbon-lang/blob/afe180dbe19144f62bf1e66296c147013de15d84/docs/design/safety/README.md#temporal-safety)
  attach place sets to owners and pointers and invalidation effects to
  operations, combining ownership and type capabilities to bound possible
  effects. See also Carbon Safety Units
  [14](https://docs.google.com/document/d/1vBgR-1hPExxj5QkqTPBRKIHg6WAY1gH-kfJlx1eGX1g/edit?tab=t.0),
  [21](https://docs.google.com/document/d/1BPx9uG8e2LqpzT-z0SJasimbs39MhOtdhwarcWu2418/edit?tab=t.0),
  [25](https://docs.google.com/document/d/1snTRAXs8AYGw0TCmKeiZQMR8suhLbpuhWJFbEohOf9Y/edit?tab=t.0),
  [36](https://docs.google.com/document/d/1iIdFpb_B9K9_uyB61PBvbYN-0OU9L06hiVGs3ESRTLs/edit?tab=t.0),
  and [39](https://docs.google.com/document/d/144k9aoV7ABxcbJChjsuIwt7iRA5Jt-NIwpeW57de2xc/edit?tab=t.0).
* **Mojo, Ante, Nim, Vale:** Carbon credits nmsmith's
  [Mojo proposal](https://gist.github.com/nmsmith/cdaa94aa74e8e0611221e65db8e41f7b),
  [Ovadia's group borrowing](https://verdagon.dev/blog/group-borrowing), and
  [Nim write tracking](https://nim-lang.org/araq/writetracking.html) for the
  effects direction; Mojo 1.0 shipped
  [experimental interior origins](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/origin-design.md#deep-dive-on-interior-origins)
  distinguishing generations on borrowed interiors.
* **Rust / Polonius:** [Polonius](https://github.com/rust-lang/polonius) also
  tracks sets of loans. The departure from Rust's `&mut` is which operations
  conflict: two mutable handles into `vector<int>` may coexist because neither
  alone has the capability to reallocate the enclosing vector.
* **C++ prior art:** [P1179R1](https://github.com/isocpp/CppCoreGuidelines/blob/5baf9fe252d034e8363217efc6e12c2215f2a442/docs/Lifetime.pdf)
  already has `pset`, `o'`, kills, joins, and `lifetime(last, {first})`; see
  [place-sets-vs-p1179.md](place-sets-vs-p1179.md) for the soundness and
  precision differences (including P1179R1's 2-pass loop bug and `before` vs.
  `after`). [P3444R0](https://wg21.link/p3444r0) §Exclusivity uses the vector +
  element aliasing example to motivate exclusive `&mut`—the exact example
  solved here without exclusivity. Upstream Clang's
  [`-Wlifetime-safety`](../clang/docs/LifetimeSafety.rst) is an optimistic,
  gradual bug-finding warning pass rather than a verification boundary.

---

## 6. Boundaries and open questions

### Known boundaries of the prototype

* **Not spatial safety:** no bounds checking, iterator ordering/reachability
  proofs, or null checks.
* **Single-threaded, no exception unwinding:** concurrency and exceptional
  cleanup paths are not modeled.
* **Audited libc++ slice only:** default allocators on `vector`, `string`
  (`char`, default traits), `string_view`, `span` (integral `T`), `variant`,
  `back_insert_iterator`, `views::{all,filter,transform,split}`, a few
  operations of `unordered_map` with integral keys, and audited
  classic/range algorithms. Custom allocators, other associative containers,
  `shared_ptr`, `vector<bool>`, `assign_range`/`append_range`/
  `ranges::to`, and arbitrary user pointer graphs are not yet modeled.
* **Lazy pipeline limits:** single-`return` unary lambdas with reference
  captures, at most one `transform` projection per pipeline, no passing a
  constructed pipeline across an inferred function boundary, and no hand-written
  `for` loops over lazy pipelines.
* **`unordered_map` limits:** `erase`, `extract`, `merge`, `swap`, copies,
  moves, `insert`, `emplace` and overloads with a hint have no contracts.
  Keys are never compared, so an effect on one mapped value applies to all of
  them. An initializer list needs scalar mapped values.
* **Rejected constructs:** raw `new`/`delete`, casts, unions, placement new,
  coroutines, recursive inference without an explicit contract, indirect calls,
  and open virtual dispatch.

### Open question: virtual dispatch and type erasure

See [place-sets-effects.md §6](place-sets-effects.md#6-from-templates-to-actual-runtime-erasure)
and the compile-only cases in [place-sets-virtual.cpp](place-sets-virtual.cpp).
Open virtual dispatch is currently **rejected** (qualified calls and `final`
targets can use their direct contract).

**The contract of a virtual slot and the contract of the base body need not
agree.** An empty `Base::touch()` says nothing about what `Derived::touch()`
might invalidate. Even if `Derived::touch()` clears only its own `Derived::b`, a
caller of `f(Base& base, int& x)` can pass `f(d, d.b[0])` without `f` ever
knowing `Derived` exists:

| Possible bound on `Base::touch()` | Clear `Base::a` | Clear `Derived::b` | Clear an unrelated `*target` |
|---|---|---|---|
| No invalidation | No | No | No |
| Only storage owned by the derived part | No | Yes | No |
| All storage owned by the complete receiver | Yes | Yes | No |
| Also include named external dependencies | As declared | As declared | Only if covered |

The hard design questions for both virtual methods and erased callables
(`std::function`, `function_ref`) are: how to name derived or captured storage
at the base/erased boundary without leaking concrete derived types, how upcasts
and closure conversions verify substitutability, and how to bound external
borrowed targets (`Derived` holding `V* target`). Compare Chandler Carruth's
[NDC TechTown slides 49–54](https://chandlerc.blog/slides/2026-ndc-techtown-memory-safety),
Carbon Safety Units
[36](https://docs.google.com/document/d/1iIdFpb_B9K9_uyB61PBvbYN-0OU9L06hiVGs3ESRTLs/edit?tab=t.0)
and [56 §6](https://docs.google.com/document/d/1j1DvXHBo32YJlV1o2Y8HTVkkwPfxDFB9wH7ouOGQ6wM/edit?tab=t.0),
and Mojo's
[trait access refinement](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/exclusivity-trait-abstraction.md#trait-requirements-and-conformance-checking).
