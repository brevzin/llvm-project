<!-- Copyright Jump Trading LLC -->

# Place sets for C++: what would we have to check?

This fork now has an **opt-in prototype**, not a verified safe dialect.
[Contract vocabulary](#contract-vocabulary) · [Run the experiment](#experiment-in-this-fork) ·
[Comparison with P1179R1](place-sets-vs-p1179.md) ·
[Pre-implementation reviews](place-sets-review.md) ·
[Step 10: effect polymorphism investigation](place-sets-effects.md).
The design below is the target; the experiment section describes the much
smaller implemented subset.

Let `V` be `std::vector<int>` and `I` its iterator. For a nonempty `V v`,
I'd like to keep writing this:

```cpp
auto i = v.begin();
auto j = i;
fill(i, v.end(), 42);
*j = 0;                   // fine, even if fill wrote this very int
v.clear();                // fine, even though i and j are still in scope
```

Adding `++j;` at the end must make the program ill-formed. So must hiding the
`clear` behind a separately compiled function and then using `j`. Conversely,
if `v` is a vector of `int`, no amount of writing through `i` should invalidate
`j`. No special iterator-pair object, no change to `auto`, no runtime borrow
counter, no claim that two mutable references don't alias.

**Target guarantee:** checked, single-threaded code cannot use a dependency after
its object has died or its region generation has been invalidated. Assume valid
entry arguments, correct trusted primitives and no unrelated UB. The guarantee
covers implicit uses and calls out of the current function. It's OK to lose
precision and reject a program. It isn't OK to lose track of a dependency and
accept it. This is a temporal guarantee: it doesn't catch `*v.end()`.

A **dependency** says what needs to stay valid for a particular use. It
doesn't reserve the storage or grant exclusive access. Earlier sections and
experiments also call these loans or borrows. A **place** is a compile-time
name for an object or part of one. A **place set** bounds the possible
sources of **one** dependency. If `p = c ? &x : &y`, the set
is `{x, y}`. To use `*p` we need **both** alternatives to be live unless we
can narrow the set. For a vector we need a name for all its elements without
knowing how many exist. Call it `v.elements`. It can expire independently of
`v`. That last distinction is what makes a simple outlives relation between
`v` and an iterator insufficient.

Keep four facts distinct:

| Fact | Example | What it tells us |
|---|---|---|
| Interior region | `elements` declared on `V`, instantiated as `a.elements` | What this owner can invalidate independently of itself. It needn't be physically inside `a`. |
| Place set | `{a.elements, b.elements}` | Where a handle may point. Computed by the checker; can also include ordinary locals and fields. |
| Generation | `a.elements` before vs. after `clear()` | Which loans have expired. Reusing storage doesn't revive them. |
| Sequence identity | Both endpoints obtained through the same stable `V& r` | Which positions must belong to the same sequence, even when `r` could denote either vector. |

Declare regions, not sets. A region groups many elements even when we know
exactly which vector we have. A set can express uncertainty between owners.

Rust's [Polonius](https://github.com/rust-lang/polonius) also tracks sets of
loans. The departure from Rust's ordinary `&mut` is about which operations
conflict. Two mutable handles may coexist and access the same
`int`. Neither handle by itself has the power to resize its enclosing vector.

## Contract vocabulary

| Category | Question | Vocabulary |
|---|---|---|
| Representation | What does a value own or depend on? | `owns`, `depends_on`, `points_into`, `sequence` |
| Preconditions | What must the caller establish? | `uses`, `disjoint`, `same_sequence`, `survives` |
| Effects | What may the operation invalidate? | `invalidates`, `destroys` |
| Postconditions | What relationships hold on normal return? | `returns_from`, `copies`, `transfers`, `clears`, `stores` |

### Representation

* **`owns(elements, T, disjoint)`** names a region of `T` objects owned by
  this object. The optional `disjoint` says the storage is separate from the
  owner. It doesn't say that moving the owner transfers the storage.
* **`depends_on(nodes, order)`** names two independent dependencies carried
  by a value. Each has its own possible sources and validity. The names
  aren't C++ template arguments, and neither dependency grants exclusivity.
* **`points_into(nodes)`** on a pointer field connects the representation
  to the named region or dependency. The checker can then infer what a
  method uses by checking which fields it reads.
* **`sequence(order)`** selects the dependency that identifies the traversal
  for generic iterator-pair operations. A single dependency needs no selector.

An **origin** is the place set supplying one dependency. `origin(h)` selects
it when `h` has a single dependency. With several, name the one you mean:
`it.nodes` or `it.order`. In `from(elements = this.elements, parent = this)`,
`this.elements` names what the receiver depends on; `this` names the receiver
object itself.

### Preconditions

* **`uses(this.elements)`** requires the named dependency to be live for this
  operation. An explicit interface requires all dependencies of an input by
  default. A narrower declaration is checked against the body.
* **`disjoint(x, v.elements)`** requires that `x` and the vector's element
  storage cannot overlap. It doesn't rule out other mutable aliases.
* **`same_sequence(first, last)`** requires both positions to belong to the
  same sequence. It doesn't prove ordering, reachability, or bounds.
* **`survives(x, invalidates(v.elements))`** requires `x` to remain valid
  across that particular effect. The checker infers this when the body uses
  `x` after possible invalidation. It is inspection notation, not a writable
  attribute.

### Effects

* **`invalidates(r)`** permits retiring the current generation of `r`.
  Independently allocated descendants can survive relocation, as when
  growing a `vector<vector<int>>` transfers the inner buffers.
* **`destroys(r)`** permits retiring the elements and their owned descendants.
  Clearing the outer vector can destroy the inner buffers too. Neither effect
  promises that the operation actually happened on every path.

### Postconditions

* **`returns_from(p)`** bounds the sources of the returned dependency.
  `from(p)` is the spelling inside `lifetime_checked` and in inferred
  summaries. For a same-type handle result, `from(first)` preserves all of
  `first`'s dependencies, not necessarily its position.
* **`copies(x)`** says that every new element is constructed from an element
  of `x`: a braced list, another owner's region, or a range. It doesn't say
  that those constructors are harmless, or what the elements depend on. The
  checker finds out, by checking the selected constructors.
* **`transfers(src.elements, this.elements)`** moves responsibility for
  existing storage to a new owner. Live dependencies follow the allocation;
  expired ones don't revive. Inferred `storage(...)` summaries can describe
  several possible destinations.
* **`clears(r)`** guarantees that every entry present on arrival has been
  removed on every normal exit. New entries may have been added since.
* **`stores(out.elements, s.characters)`** says that entries written by the
  call may still depend on `s`'s characters. On a **class**, `stores` instead
  restricts the sources of *all* entries at checked boundaries. See the
  [invariant review](place-sets-invariants.md).

### Why both `uses` and `from`?

| Operation | Must be live to dereference | Returned reference depends on |
|---|---|---|
| This libc++'s filter iterator | `elements` | `elements` |
| [Rehash model](place-sets-rehash.cpp) | `nodes` and `order` | `nodes` |

Reordering invalidates the iterator, so you can't dereference it again.
But a reference obtained **before** reordering remains valid. `uses` answers
whether you can perform the operation now; `from` answers what must stay
alive afterward. A visible definition can infer both.

## What comes from where?

- Carbon's [#8118](https://github.com/carbon-language/carbon-lang/blob/afe180dbe19144f62bf1e66296c147013de15d84/proposals/p008118-memory-safety-intro.md)
  is an overview, not a finished checker or syntax. Its [temporal safety section](https://github.com/carbon-language/carbon-lang/blob/afe180dbe19144f62bf1e66296c147013de15d84/docs/design/safety/README.md#temporal-safety)
  puts a set of places on an owner, another on a pointer, and an invalidation
  effect on operations that may destroy owned storage. The hybrid design uses
  ownership and type capabilities to bound what effects are possible.
- The Mojo connection is real. Carbon explicitly credits nmsmith's independent
  [proposal **for** Mojo](https://gist.github.com/nmsmith/cdaa94aa74e8e0611221e65db8e41f7b),
  [Ovadia's group borrowing](https://verdagon.dev/blog/group-borrowing), and
  [Nim write tracking](https://nim-lang.org/araq/writetracking.html) for the
  effects approach. The earlier non-exclusive borrow design drew on Ante.
  Mojo 1.0 [shipped experimental interior origins](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/docs/site/releases/v1.0.0.md):
  `list[0]` can borrow a named interior of `list`. The [design notes](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/origin-design.md#deep-dive-on-interior-origins)
  distinguish generations, and describe the cost of invalidating on any
  potential mutation of the base. Neither the term nor the whole Carbon model
  should simply be attributed to Mojo.
- C++ already has remarkably close prior art. [P1179R1](https://github.com/isocpp/CppCoreGuidelines/blob/5baf9fe252d034e8363217efc6e12c2215f2a442/docs/Lifetime.pdf)
  has `pset`, `o'` for things owned by `o`, kills, joins, function contracts,
  and even `lifetime(last,{first})` for iterator pairs (p. 37). §1.3 explicitly
  excludes some aliasing and checking owner internals. The interesting change
  is **which facts must be proved before a program is accepted**, not renaming
  points-to sets. [P3444R0](https://wg21.link/p3444r0) §Exclusivity uses a
  vector and a possibly aliasing element to motivate exclusive mutable safe
  references. Let's try to solve that exact example without exclusivity.

## The deciding example: order matters

```cpp
[[clang::lifetime_checked(invalidates(v.elements))]]
int before(V& v, int const& x) {
    int r = x;
    v.clear();
    return r;
}

[[clang::lifetime_checked(invalidates(v.elements))]]
int after(V& v, int const& x) {
    v.clear();
    return x;  // error in the definition: x might be an element of v
}
```

`before(v, v[0])` should work for nonempty `v`. If we ban overlapping
arguments at every call, we lose this as well as `v.push_back(v.front())`.
If we pretend distinct parameter names name distinct objects, we accept
`after(v, v[0])`. If we record only what the function invalidates *on return*,
we miss the error **inside** `after`.

One way to repair `after` is to copy before clearing. Another is to change the
interface:

```cpp
[[clang::lifetime_checked(disjoint(x, v.elements), invalidates(v.elements))]]
int after(V& v, int const& x);

V a{1}, b{2};
int n = 3;
after(a, n);      // OK
after(b, b[0]);   // error here, not in the now-valid definition
```

No call-site annotation. The caller proves the precondition; the definition
gets to assume **only** the declared separation. A wrapper passing two unknown
parameters must in turn prove or propagate it. The implementation can suggest
this repair, but must not silently strengthen a public interface. The caller
needn't see the order of operations in the implementation.

There are two different proof obligations here. Inside a function, distinct
parameters **may** overlap. A kill must account for every such overlap. But
when validating a summary, the declared effect **must** cover the actual kill:

```cpp
[[clang::lifetime_checked(invalidates(a.elements))]]
void wrong(V& a, V& b) { b.clear(); } // error: a and b could be distinct
```

The same rule applies to `from(x)`: possible aliasing isn't a proof that it's
safe to return `y`.

## Step 3: opt in once, state exceptions

```cpp
namespace [[clang::lifetime_checked]] app {
    int const& larger(int const& x, int const& y) { return x < y ? y : x; }

    [[clang::returns_from(x)]]
    int const& first(int const& x, int const& y) { return x; }

    [[clang::invalidates(v.elements)]]
    void reset(std::vector<int>& v) { v.clear(); }
}
```

Use `-flifetime-checking` for non-system C++ definitions or put the marker
on a namespace definition, class or function. An effect clause on a function
is also an opt-in. Opaque legacy declarations don't become verified by being
included in a checked file. A declaration with no checked definition or
explicit trust cannot be called. Lambdas are still analyzed in context.

The original signature default (still used for **explicit** function
contracts without further clauses) allows no external invalidation, escape or
extra aliasing precondition. Step 16 instead infers summaries for unannotated
visible definitions inside a checked scope. For a signature-only borrowed result,
use the union of compatible reference targets and handle origins, including
the receiver. Match unqualified scalar targets. A record reference contributes
`p.any`, not a list of fields or regions computed from the definition. This
is true even for `struct B;` where we know nothing about its representation.
Check returns against that upper bound. See Step 9 for how the caller uses it.

With a bare function-level marker on `first`, `auto& r = first(n, 0); use(r);`
is rejected. With either the explicit `returns_from(x)` or inference, it is
accepted. `larger` still needs the union. The [defaults tests](../clang/test/SemaCXX/lifetime-place-defaults.cpp)
check both cases, including that the implementation can't lie about `x`.

The same [control corpus](place-sets.cpp) went from 34 per-function opt-ins to
one namespace marker and 7 annotated functions in Step 3. After Step 16,
only the two helpers with writeback or callback effects need clauses.
That count excludes the library boundary and the unverified `opaque` declaration.

## Explicit contracts

`owns(name, T)` declares a typed owned region. `lifetime_region(name)` remains
available for an untyped domain. `lifetime_handle` marks a value carrying one
borrow. `lifetime_checked` on a function states a contract to verify or
explicitly trust. Bare `[[clang::lifetime_checked]]` means no externally
visible invalidation, no borrow escaping except through the default return
sources, and no extra precondition. It does **not** mean pure. Local destruction
is fine.

```cpp
[[clang::lifetime_checked(from(x, y))]]
auto choose(bool c, int const& x, int const& y) -> int const& {
    return c ? x : y;
}

// The default suffices for this single handle. Here it is written out.
[[clang::lifetime_checked(from(origin(s)))]]
auto front(std::span<int> s) -> int& {
    return s.front();
}

struct [[clang::lifetime_handle]] iter {
    [[clang::lifetime_checked]]
    int& operator*() const { return *p; }

    [[clang::returns_from(this)]]
    iter& operator++() { ++p; return *this; }

    [[clang::same_sequence(a, b)]]
    friend bool operator==(iter a, iter b) { return a.p == b.p; }

    int* p;
};

struct [[clang::owns(elements, int, disjoint)]] vec {
    [[clang::lifetime_checked(trusted, from(this.elements))]]
    iter begin();

    [[clang::lifetime_checked(trusted, from(this.elements))]]
    iter end();

    [[clang::lifetime_checked(trusted, destroys(this.elements))]]
    void clear();

    [[clang::lifetime_checked(trusted, same_sequence(i, this.elements),
                              destroys(this.elements), from(this.elements))]]
    iter erase(iter i);
};
```

`this` in a contract names the implicit object, not a pointer. `*i` borrows
what `i` points into. Prefix `++i` returns the iterator slot itself. In
`auto& r = ++i; i = b.begin();`, `r` sees the new loan from `b`. A trusted
operation promises not to retarget an incoming handle unless modeled. Only
trivial copy/move construction and assignment propagate loans automatically;
a converting constructor needs its own `from(origin(source))` contract.

Parse function contracts as a small grammar, **not** C++ expressions.
Resolve names after collecting parameters, as `lifetime_capture_by` does in
[`SemaDeclAttr.cpp`](../clang/lib/Sema/SemaDeclAttr.cpp). Normalize parameters
by index across redeclarations. A region is scoped to the class, adds no data
member, and is only nameable in contracts. Reject ambiguous field/region names.
No calls, overloaded operators or conversions run in a contract.

The attribute spelling is a prototype convenience, not the enforcement
mechanism. In this fork the attribute itself opts in to mandatory diagnostics,
even under `-w`. Other compilers may silently ignore these tokens; the control
file guards the opt-in with `__has_cpp_attribute`. A production design needs a
checked build mode that also catches accidentally missing attributes.

- A place expression names storage, not a value computation. `x` names the
  referent of a reference, `p.left` an ordinary subobject, `v.elements` a
  declared ownership domain, `origin(s)` the places borrowed **by the value**
  of `s` on entry. `from(s)` would refer to the local span object, which dies!
  Copying a span doesn't borrow the old span. Conversely returning `I&` to an
  iterator variable is different from returning `I` by value.
- `from(a,b)` bounds the result's possible sources by their union. At a call,
  substitute actuals, not just types. Check every return against the bound and
  check validity through exit cleanups. A local can't be smuggled out by
  claiming it came from an argument. Preserve a result's sequence identity
  if all permitted sources provably share it. Thus `find_value` returning
  either `first` or `last` keeps their common identity, not merely the union
  of their possible owners. `from` does not make a stale borrow valid.
- `invalidates(P)` is an upper bound on what the function **may** invalidate,
  on any path, including exceptions. The caller invalidates old dependents
  before installing normal results. `from(v.elements)` denotes the surviving
  owner's **post-call** domain. In contrast `origin(i)` is an incoming loan,
  not a license to refresh it. The body of `erase` must actually produce a
  fresh result, not return a saved invalid iterator. The path to the owner
  must itself survive; fresh interior loans still depend on its ancestors.
- `disjoint` and `same_sequence` are obligations, not overload constraints,
  assertions, or UB if false. Prove them after normal overload resolution or
  diagnose. `disjoint` compares ownership subtrees, including owned storage
  and subobjects, not just byte ranges. `disjoint(outer, outer[0])` fails.
  A by-value view needs `origin(s)` to name borrowed storage, not `s`.
  Contracts must agree across declarations. No new alias assumptions
  in the optimizer. An erased ABI still needs an ODR/contract consistency rule
  and a way to prevent a checked declaration from silently binding to an
  unchecked definition. Initially require a visible verified definition or an
  explicit trusted import; a declaration alone is not proof.

I'd start with explicit contracts on interfaces and inference for locals. An
alternative to `from` is named place parameters on types, e.g. `iter<P>`.
Those are handy for stored borrows, but making `P` an ordinary template
argument would make `a.begin()` and `b.begin()` have different C++ types,
affecting deduction, assignment and ABI. A second alternative is parameter
attributes like `lifetimebound`; they don't naturally describe a union of
projections, disjointness, or an invalidation. Use erased facts, not ordinary
template arguments or ignorable hints. No general output-parameter contract
yet: reject unmodeled borrow stores rather than forget them. For the first
iterator experiment, model `++i` as a primitive that preserves its origin and
sequence. Don't infer that behavior from an operator's name.

## Iterator pairs require two different questions

```cpp
[[clang::lifetime_checked(same_sequence(first, last))]]
void fill(I first, I last, int value) {
    for (; first != last; ++first)
        *first = value;
}

auto first = c ? a.begin() : b.begin();
auto last  = c ? b.end()   : a.end();
fill(first, last, 0);            // never OK

V& r = c ? a : b;
fill(r.begin(), r.end(), 0);     // always OK
```

For distinct local vectors, all four iterators have the same possible sources
`{a.elements, b.elements}`. Even equality of those sets proves nothing about
pairing. Both pairs are temporally live. We need two separate checks:

1. **May this invalidate me?** Union possible sources at joins. A clear of
   either `a` or `b` invalidates a subsequent use of any of these iterators.
2. **Must these be the same sequence?** Keep a symbolic identity for the
   selected sequence independently of the may-set. `r` is one stable selection;
   both projections use that same selection. Copies and increments preserve
   it. Independent selections don't establish equality. At a join keep only
   equalities true on every incoming edge. In a loop a re-executed selection
   need not pick the same owner as the previous iteration; a source location
   is not an identity. Forget a relation rather than guess.

This second check is an *additional* range property. `fill(v.end(), v.begin(),
0)` on a nonempty vector passes it. Reachability, dereferenceability, bounds
and the semantics of arbitrary sentinels need their own proofs or hardened
operations. Start with ordinary vector iterators, not all `input_iterator`s.
`end()` doesn't refer to a live element; it depends on sequence state even for
an empty vector. Comparing a stale end is a use. A useful future refinement
is separate invalidation of past-the-end positions and element references.

The next test is `i = v.erase(i)`: consume valid inputs, kill old dependents,
then bind a fresh result. `auto old = i;` before the erase must leave `old`
stale. A cached `last` is also stale. A loop that re-reads `v.end()` and uses
the returned iterator works. Initially over-invalidate *all* old positions on
any erase, even when the standard preserves a prefix.

## What a checker has to keep true

Think of a loan as a dependency on a particular lifetime, not just an address.
At each program point every actual dependency of every tracked handle must be
covered by its abstract state. If any possible dependency has expired, the
state must include `invalid`. A concrete implementation needn't count epochs:

| Operation | Transfer / proof obligation |
|---|---|
| Borrow | Check source alive. Record root, projected path and dependencies, including owning ancestors. |
| Copy, project, return, pass, compare, increment, dereference | Require valid inputs; carry all relevant dependencies forward. Include implicit conversions and temporaries. |
| Invalidate `P` | Mark **every existing** loan that may depend on `P` or its descendants possibly invalid. Include aliases, not just syntactic prefixes. Don't kill the owner when only its interior dies. |
| Overwrite a handle | Replace facts only for a definitely identified slot, otherwise weakly update every possible target or reject. Old copies keep their invalid bit. Destruction/assignment that observes the old value counts as a use. |
| Branch / loop | Union possibilities and invalid bits, intersect guarantees; iterate to a fixed point. Reissuing a loan at the same instruction must not revive old copies. |
| End of lifetime | Invalidate the object and owned descendants. Process actual C++ destruction order, full-expressions, lifetime extension and unwind edges. |
| Call | Check all legal argument evaluation orders and recheck at entry. Prove preconditions, apply all possible effects, then install results. Unknown target or unsupported operation: error. |

Track a reference to a handle separately from the handle's current value:

```cpp
auto i = a.begin();
I const& r = i;       // r refers to slot i, not a snapshot of i's loan
i = b.begin();
b.clear();
return *r;            // error; clearing a instead would be fine
```

A read through `r` uses the **current** inner state of every possible slot.
A write through an ambiguous alias must also drop any sequence equalities it
could invalidate. `const` on `r` does not freeze `i`.

A may-overlap relation must account for ownership as well as address ranges:
`&v` and `&v[0]` needn't share a byte. A reference to `v` survives `clear`;
a reference to `v[0]` doesn't. Clearing `p.left` doesn't kill `p.right` if
these are independently owned vectors. But `V& a, V& b` may denote the same
vector. Distinct reference names, `const`, `&&`, and different pointers are
not separation proofs. For nested vectors, destroying an outer element also
kills its inner storage; mutating an inner vector needn't kill the outer
iterator. Start by conflating unknown element indices.

The proof argument to try is induction over execution steps. Trusted creation
introduces only live loans; copying can't remove dependencies; every operation
that can end a lifetime has a covered kill; checked calls establish this same
property under substitution for **all** permitted aliases; joins overapproximate
each predecessor. Then a use requiring absence of `invalid` cannot use a dead
loan. This is a proof obligation, not a proof for C++: one unmodeled escape,
implicit call or missing kill breaks the induction.

## Where to try to break it

- **Lying wrapper.** `[[clang::lifetime_checked]] void clear(V& v) { v.clear(); }` is ill-formed
  even if nobody calls it. The implementation cannot infer a weaker contract
  than the declaration. `const` member functions can invalidate via `mutable`
  or indirection. Ordinary writes to `int` are harmless; assigning a `T` may
  destroy owned state. `std::move` itself is a cast; check the selected move
  operation. Initially kill affected interiors on moves and swaps rather than
  guessing which borrows follow the allocation. Reparenting requires proof.
- **Hidden storage.** `[[clang::lifetime_checked]] void save(int*& out, int& x) { out = &x; }`
  violates no-escape. So do hidden stores in globals, closure objects and
  heap nodes. Supporting `pair<string_view,string_view>` needs a dependency
  per field, and `vector<string_view>` needs dependencies **in addition to**
  the vector's own storage. Reject unmodeled stores, not just bad returns.
- **Reentrancy.** `visit(v.begin(), v.end(), [&](int){ v.clear(); })` must
  fail *inside the iteration*, not merely invalidate the caller's iterators
  after `visit` returns. Check the instantiated body with the closure's
  captures and effects, or require a checked callback contract forbidding the
  conflict. Checking a specialization by type alone is insufficient: map
  captures to actual places. Clearing an independent `dst` should work, but
  the caller must see the kill of `dst.elements` too. This applies to
  comparators, destructors and allocator hooks too.
  A `const` functor can capture a mutable reference.
- **Implicit use.** A guard whose destructor reads `*p` is a use at scope exit,
  even on `throw`. `use(v.front(), (v.clear(), 0))` cannot rely on one chosen
  evaluation order. A result may be invalidated by a local destructor after
  its return expression has been evaluated.
- **Untracked operations.** Byte copies, unions, placement new, explicit
  lifetime management, raw pointer arithmetic, shared ownership, coroutines,
  foreign and indirect calls, concurrent access and static teardown need
  models or explicit rejection. Don't let a cast, type erasure or unannotated
  template specialization silently discard a contract. Do not accept an
  arbitrary raw call just because it was wrapped in a function named `checked`.

The first trusted boundary should be small: single-owner integer buffers,
their checked positions and a few primitives, with no callbacks into user code.
A region declaration alone cannot prove an allocator implements exclusive
ownership or authorize inventing a loan. Raw implementation code needs audit;
ordinary wrappers must be verified. No blanket trust in `std::vector<T, A>`
for arbitrary `T` and `A`. Calls *from* legacy C++ also don't establish checked
entry preconditions. This is a subset experiment, not a switch that makes
legacy callers safe.

## Experiment in this fork

```sh
# Read the diagnostics, including the invalidating operations. Expect failure.
build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only \
  -DCHECK_PLACES -Wno-dangling-gsl ideas/place-sets.cpp

# Check the language tests without any library headers. Expect success.
(cd build && ./bin/llvm-lit -sv ../clang/test/SemaCXX/lifetime-place-*.cpp)
```

[The implementation](../clang/lib/Sema/SemaPlaceSets.cpp) runs at translation
unit end, after pending instantiations. It checks structured ASTs rather than
extending the warning pass. [The annotated libc++ examples](place-sets.cpp)
exercise 16 negative cases and 10 positive controls. The [comparison](place-sets-vs-p1179.md)
includes a command that verifies the exact error sites.

- An ordinary checked function needs a single visible definition. Check its
  body once with symbolic parameters. At a call, use the declared summary.
  `trusted` imports a contract **without checking the implementation**, even
  when it is inline. This is how allocator internals enter the experiment.
  Simple checked member functions can also borrow from the implicit receiver.
- `contextual` is a third, experimental option for small void algorithms.
  Analyze the instantiated body in the caller's state. Step 6 removes its
  use from the corpus. There is no verification of an uncalled contextual body.
  Calls from unchecked code give no guarantees.
- Step 1 recognized `vector<int>` and `__wrap_iter` in Clang. Step 2 moves
  the contracts into [vector.h](../libcxx/include/__vector/vector.h) and
  [wrap_iter.h](../libcxx/include/__iterator/wrap_iter.h). The header-free
  [Recorder/Cursor test](../clang/test/SemaCXX/lifetime-place-handles.cpp)
  exercises the same rules with different names, representations and methods.
  An unannotated `clear()` gets no special treatment. There is **no** spatial
  check for pointer increments or dereferences.
- The checker models scalar values, simple reference bindings, field
  projections, named regions, full-expression and block expiry, branches and
  structured loops. Unsupported constructs, such as indirect calls, unmodeled
  cleanups, general writebacks or unsupported jumps, are intended to be hard
  errors. There are limits on contextual depth, analysis work and loop passes.
  This isn't an exhaustive audit of C++ ASTs, exception paths, implicit calls,
  aliasing or the library assumptions.

### Which specializations are trusted?

The annotations in libc++ are enabled in C++20 and later with this fork.
`lifetime_handle` and the original `lifetime_region` accept an optional constant
condition. Step 8 separates ownership from whether a particular operation has
a usable contract: `lifetime_when(condition)` on a method controls the latter.
The condition is an ordinary C++ expression, substituted for the specialization.
A false condition does not remove the function from overload resolution or
break unchecked callers. The operation is unavailable to checked callers.
There is no blanket trust for all element types or allocators.

### Step 4: verify the iterator

The six operations annotated on `__wrap_iter` (converting constructor,
dereference, both increments and both equality overloads) now have their
**bodies checked** on supported instantiations. No `trusted` remains in
`wrap_iter.h`. Both specializations of `span::data()` use the same rule.
The checker projects a single incoming origin through the unique pointer
field. Two pointer fields are ambiguous and rejected. For a converting
constructor the member initializer must have an allowed origin and the
body must be empty. A reference to the handle itself must return `*this`,
not just some iterator with the same origin. See `Broken` in the header-free
[handle tests](../clang/test/SemaCXX/lifetime-place-handles.cpp).

This verifies **lifetime** effects, not numeric position, equality semantics,
or bounds. The model still assumes an incoming handle is well formed. The
owner's allocation and invalidation primitives remain explicitly trusted.

To repeat the dependency test, compile a checked `int first(std::vector<int>& v)`
returning `*v.begin()` against the Step 1 headers. The Step 2 compiler rejects
`begin` for lack of a contract; it accepts the same source with the new headers.
Rebuild both components with `cd build && ./ninja.sh clang && ./ninja.sh cxx runtimes-test-depends`.

[Clang's documentation](../clang/docs/LifetimeSafety.rst) explicitly describes
bug finding. It already has loan propagation and liveness. But
[`AccessPath`](../clang/include/clang/Analysis/Analyses/LifetimeSafety/Loans.h)
currently models roots, [fact generation](../clang/lib/Analysis/LifetimeSafety/FactsGenerator.cpp)
uses recognized invalidating methods and skips some receiver shapes, and the
[driver](../clang/lib/Analysis/LifetimeSafety/LifetimeSafety.cpp) can skip big
CFGs. `-Werror` doesn't change any of that.

### Step 5: storing borrows and borrowing from nested owners

A local `struct Cursors { I i, j; };` has two independently tracked slots.
Rebinding `c.i` does not change `c.j` or an earlier copy's `i`. An alias to a
slot follows the new value. Invalidating one target doesn't prevent reading a
live sibling. This works for simple aggregate initialization and trivial copy
construction, not arbitrary record constructors, aggregate return values or
storage through an opaque reference. Unmodeled writes are rejected.

A region path is now a sequence, not a single tag. For `auto& r = m.row(0);`
and `auto i = r.start();`, the two loans depend on `m.rows` and
`m.rows.items` respectively. Invalidation kills the matching prefix and its
descendants. **Even a singleton path isn't always one sequence**: both rows
of `m` have the same abstract path. A stable row binding proves the two
endpoints match; independent row selections do not. We still conservatively
conflate arbitrary indices for invalidation. The [storage tests](../clang/test/SemaCXX/lifetime-place-storage.cpp)
use a small `Matrix` model. Step 8 also tests destruction of a real
`vector<vector<int>>`.

### Step 6: modular effects

```cpp
[[clang::lifetime_checked(rebinds(out, origin(src)))]]
void retarget(I& out, I src) { out = src; }

template<class I, class F>
[[clang::same_sequence(i, end), clang::lifetime_checked(invokes(f, origin(i)))]]
void visit(I i, I end, F f) {
    for (; i != end; ++i) f(*i);
}
```

`rebinds` is a postcondition: every normal exit must leave the slot with
`src`'s incoming origin. A conditional assignment that can leave `out`
unchanged fails in the definition. It doesn't promise that the position is
unchanged, only the borrow. The caller updates the actual slot, not copies.

`invokes` permits zero or more calls to a callback that preserves the named
sequence. Inside the specialization, the checker assumes all other incoming
loans might be invalidated. The [negative definition test](../clang/test/SemaCXX/lifetime-place-effects.cpp)
fails even when instantiated with a no-op lambda. At the call site we check
the actual closure against the protected loan, iterating its effects to a
fixed point. A callback may clear a separate output vector, but old iterators
into that vector are then invalid in the caller. We no longer replay the
algorithm body in the caller. This is **not** general effect polymorphism:
these clauses support one effect on a void free function, other arguments
by value, direct lambdas taking one integer by value and returning void,
and only simple reference captures. The lambda body must be visible.

### Step 6: separate compilation experiment

```cpp
// shared header (Itanium C++ ABI only)
[[clang::lifetime_checked(external, invalidates(v.elements))]]
void clear(V& v);

// provider includes the header
void clear(V& x) { x.clear(); }
```

A bare opaque declaration is still not a proof. `external` explicitly opts
into a **different symbol name** for a non-template free function. Put the
entire contract on its first declaration. The provider checks the definition
against that declaration by parameter index; the client uses only its summary.
A compiler-generated ABI tag includes the canonical return type, parameter
names in order and the tokenized contract. This is deliberately conservative:
use one shared header; even equivalent rewritten contracts can fail to link.
A mismatched or unannotated provider doesn't normally export the requested
symbol. [The codegen test](../clang/test/SemaCXX/lifetime-place-external.cpp)
compares client, provider and legacy symbols. Ordinary checking has no new
mangling. This isn't protection against deliberately forged symbols, bad
trusted imports, inconsistent type definitions or other ODR violations.

### Step 7: two command-line programs

Run `bash examples/place-sets/check.sh` after building Clang, libc++ and
`count`. The script uses `-flifetime-checking`, runs the programs and compares
to `build/bin/count` and the system `uniq -c`. It also compiles two negative
cases with warnings disabled. No test runs a dangling dereference.

- [count.cpp](../examples/place-sets/count.cpp) ports the line-counting core
  of [LLVM's count](../llvm/utils/count/count.c) to a reusable vector. It
  needed **no lifetime annotations on the counting loop or its function**.
  The `fread` bridge and command-line/error handling are trusted. In
  particular we have not verified the capacity passed to `fread`.
- [uniq.cpp](../examples/place-sets/uniq.cpp) implements the streaming `-c`
  behavior on stdin in the C locale, not the full set of GNU options. Its
  `main` needs no annotations. Four stdio adapters are trusted. The effects
  of all four checked helpers are inferred as of Step 16: input and replacement
  invalidate the destination, replacement must preserve source iteration,
  and equality and printing require paired endpoints. Swapping the order of replacement and printing invalidates
  the saved iterators. Mixing endpoints of the two live buffers is a different
  error. Both are diagnosed.

The cases include empty lines, embedded NUL and non-ASCII bytes, a missing
final newline and reads on either side of a 4096-byte boundary. These examples
exposed a need to join the two paths through short-circuit expressions. They
also show where the trusted boundary still is: storage management and C I/O,
not ordinary iteration.

### Step 8: typed ownership and destruction

A region declaration describes **what lives there**, not which operations are
safe. In particular, knowing that an object owns `T`s does not justify calling
arbitrary code in `T::~T`. Compare [Carbon's ownership design, Safety Unit 39](https://docs.google.com/document/d/144k9aoV7ABxcbJChjsuIwt7iRA5Jt-NIwpeW57de2xc/edit?tab=t.0).
The spelling below is implemented in the [header-free tests](../clang/test/SemaCXX/lifetime-place-ownership.cpp):

```cpp
template<class T>
struct [[clang::owns(items, T, disjoint)]] Allocation {
    [[clang::points_into(items)]] T *first;
    [[clang::points_into(items)]] T *last;
    [[clang::lifetime_checked]] T *begin() const { return first; }
    [[clang::lifetime_checked]] bool empty() const { return first == last; }
    [[clang::lifetime_checked(trusted, destroys(this.items))]] void clear();
};

struct [[clang::region_alias(values, storage.items)]] Buffer {
    Allocation<int> storage;
    [[clang::lifetime_checked]] int *data() { return storage.begin(); }
    [[clang::destroys(this.values)]] void reset() { storage.clear(); }
};
```

- `points_into` relates a representation pointer to a region. The pointee
  and element types must agree. This covers boundary positions, not just
  dereferenceable pointers. It does **not** make uninitialized capacity into
  live elements. The owner still has to maintain its representation invariant.
- A region alias expands to the underlying field and region declarations,
  so invalidation through either name affects the same borrows. An alias
  creates no additional ownership or destruction obligation.
- `invalidates` on a typed region permits relocation. It expires borrows of
  the elements and of overlapping storage. A separate descendant allocation
  marked `disjoint` may survive. Without `disjoint`, assume possible overlap.
  Legacy untyped invalidations conservatively retire all descendants.
- `destroys` is an upper bound on possible destruction, not a command to
  destroy every element. It retires all descendants, including disjoint ones,
  and requires a destruction contract for the element type. A wrapper cannot
  promise only shallow invalidation when destroying class objects. For scalars
  the two effects coincide. Neither annotation changes runtime behavior.
- Implicit cleanup checks the type graph: owned elements, ordinary fields and
  bases. A checked destructor may retire its own storage without writing an
  effect clause. An unknown nontrivial destructor is **not** assumed local.
  The checker doesn't yet model destructor effects through external borrows,
  the number/order of live elements, general unwinding or allocator hooks.

The [vector tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-place-sets.verify.cpp)
exercise the distinction. The primary template owns `elements` of `T`.
For raw representation pointers, Clang checks the bodies of `size()`,
`empty()` and `capacity()` even if `~T` is unknown. `clear()` with the default
allocator requires locally destructible `T`; it doesn't need to know how to
move `T`. At this step growth and single-element erase were restricted to
arithmetic values and the default allocator. Step 14 lifts the arithmetic
restriction for append. `~vector()` still trusts the implementation
of storage reclamation, **not** arbitrary element destructors. This is not a
proof of general `vector<T>` or a model for `vector<bool>`.

### Step 9: what a return contract actually promises

```cpp
struct Pair { int a, b; };

[[clang::returns_from(p.a)]] int* left(Pair& p)  { return &p.a; }
[[clang::returns_from(p.b)]] int* right(Pair& p) { return &p.b; }
[[clang::returns_from(p.any)]]
int* pick(Pair& p, bool c) { return c ? &p.a : &p.b; }
```

- `p` means the object itself. `p.a` means that field, not another field
  with the same lifetime. Paths can continue through fields and typed regions,
  for example `this.data.elements`. A region alias denotes the same path as
  its expansion. A stored pointer's target is not a subobject of the record.
- `p.any` permits the object, its subobjects and its owned descendants. This
  terminal wildcard is for return sources, not a new kind of invalidation or
  a way to dereference arbitrary pointer members. For a scalar `x.any` is
  just `x`. For a modeled single-loan handle we use its carried origin.
- A wildcard loan is affected by a kill **below** its root. Both `a` and `b`
  in a pair of buffers can invalidate a borrow from `pair.any`. An explicit
  `pair.a.any` excludes `pair.b`. Where a complete representation consists
  solely of pointers into typed scalar regions, the caller can narrow possible
  storage to the matching element type. This doesn't turn a wildcard into
  proof of sequence identity.
- `left(p) - &p.a` is provable. `right(p) - left(p)` is rejected, as are two
  independent calls to `pick`, even though both have the same single wildcard
  source. A copy of a stable selection preserves its identity. Similarly, a
  field of an arbitrary collection element need not belong to the same array
  as the corresponding field of another element.

For `int& field(B& b, int& x)`, the signature default is `from(b.any, x.any)` in **every**
translation unit. Previously an incomplete `B` silently disappeared from the
set. A wrapper promising only `from(x)` could compile and link even when the
provider returned `b.i`. The [cross-TU regression](../clang/test/SemaCXX/lifetime-place-wildcards.cpp)
checks the wrapper with and without `B`'s definition. Explicit `external`
contracts now use a `places2_` ABI tag: rebuild both sides of those interfaces.

An independent [scope fix](../clang/test/SemaCXX/lifetime-place-storage.cpp)
closes a declaration's implicit block in an unbraced `if`, `else`, or loop
body before the join, increment or next iteration.

### Step 11: conditional effects and closed dispatch

[Step 10](place-sets-effects.md) asks what to publish about a callback.
[Step 11a](place-sets-effects.md#step-11a-what-the-checker-now-infers) checks
`after(fn, x)` and `before(fn, x)` by deriving a summary per specialization
and substituting the **value** of the closure, including the actual places it
captures. It doesn't recheck the template body per caller.

Peter Dimov's example provides the complementary case: the closure has
**no captures**. Its argument supplies all the effects. In a checked scope:

```cpp
using Var = std::variant<int, std::vector<int>>;

void f(Var& v, int& x) {
    v.visit([](auto& e) {
        if constexpr (requires { e.clear(); })
            e.clear();
    });
    ++x;
}

void example() {
    Var v;
    auto& w = v.emplace<1>();
    w.push_back(42);
    f(v, w[0]); // error here; note on ++x
}
```

The [libc++ test](../libcxx/test/libcxx/utilities/variant/lifetime-place-sets.verify.cpp)
uses real `variant` and `vector`. The [header-free test](../clang/test/SemaCXX/lifetime-place-alternatives.cpp)
uses a different type and API. Clang doesn't look up either library by name.

Each arm starts from the same state. Bind the visitor parameter to the
corresponding region, check the instantiated body (only the selected branch
of `if constexpr`), and join the exits. The integer arm has no effect; the
vector arm can destroy its elements. We don't need to track the active index
to reject this example. Unlike virtual dispatch, the set of possible calls is
finite and known.

### Step 12: ownership packs

`variant` no longer needs a dedicated class attribute or compiler rules for
what replacement means. Here's the [library contract](../libcxx/include/variant)
with macro spellings and unrelated constraints removed:

```cpp
template<class... Ts>
class [[clang::owns(alternatives, Ts...)]] variant {
public:
    [[clang::lifetime_checked(trusted, constructs(this.alternatives[0]))]]
    variant();

    template<size_t I, class... Args>
    [[clang::lifetime_checked(trusted, destroys(this.alternatives...),
        constructs(this.alternatives[I], args...), from(this.alternatives[I]))]]
    variant_alternative_t<I, variant>& emplace(Args&&... args);

    template<class Self, class F>
    [[clang::lifetime_checked(trusted, invokes_one(fn, self.alternatives...))]]
    decltype(auto) visit(this Self&& self, F&& fn);

    [[clang::lifetime_checked(trusted)]] ~variant() = default;
};
```

- `owns` expands a type pattern into ordinary typed regions. Equal types at
  different indices have distinct identities. Nothing here says that only
  one region is live. The header-free `Product` test has two simultaneously
  live packs, including `owns(copies, Cell<Ts>..., disjoint)`.
- `destroys(this.alternatives...)` expands into a possible kill of each region
  **and its descendants**. `from(this.alternatives[I])` names the fresh region
  after those kills. An index is a decimal constant or a named integral
  function template parameter, not necessarily the first template argument.
- `constructs` checks the indicated element's construction. This admits
  `variant<vector<int>, int>` as well as the other order. The spelling above
  includes Step 13's forwarding extension. Trusting the defaulted destructor
  covers the opaque storage machinery; the checker still checks destruction
  of every owned type.
- `invokes_one` promises a synchronous call on one of the named regions. It
  does not promise the visitor is safe. For now this covers an lvalue source
  and a captureless generic void lambda with exact reference bindings.

In Peter's example `w` borrows `v.alternatives[1]` and `w[0]` borrows
`v.alternatives[1].elements`. In a checked scope a visible unannotated void
wrapper taking an owner with a region pack can infer delegated effects.
`f` requires `x` to survive destruction of `v.alternatives[1].elements`.
An independent integer passes; `w[0]` does not. Moving `++x` before the visit
removes the requirement but leaves old element borrows stale. `w` itself
survives. An explicit interface still needs to supply the disjointness proof;
`destroys(v.alternatives[1].elements)` alone cannot justify the later `++x`.

### Step 13: construction is a delegated call

In `constructs(path, args...)`, the selected region determines `T`. The
checker asks Clang's initialization machinery which constructor would be used
for `T(std::forward<Args>(args)...)`, preserving the instantiated parameters'
cv-qualifications and reference categories. It applies that constructor's
contract to the actual argument places. Trusting `emplace` grants no trust to
an unknown constructor. This works for a [single-slot owner](../clang/test/SemaCXX/lifetime-place-construction.cpp)
as well as [libc++ variant](../libcxx/test/libcxx/utilities/variant/lifetime-place-sets.verify.cpp).

Order matters even if the constructed type is just `int`. Compare these
calls independently:

```cpp
std::variant<int, std::vector<int>> v;
auto& old = v.emplace<1>(3, 42);
v.emplace<0>(old[0]);     // error: the forwarded int& would dangle
v.emplace<0>(old[0] + 0); // OK: the load precedes destruction
```

1. Bind the arguments. An lvalue passed to a forwarding reference has not
   yet been copied, even when the eventual constructor takes it by value.
2. Apply the wrapper's possible invalidations. Every forwarded source has to
   survive until construction.
3. Check the selected constructor's preconditions and apply its effects.
   It can invalidate unrelated loans, but not its destination storage.
4. Only now establish the fresh `from` result.

For example, `Reset(vector<int>& v, int& x) : saved(x) { v.clear(); }`
can be checked with `destroys(v.elements)`. The constructor reads `x` before
clearing `v`. If a different overload taking `int&&` doesn't clear `v`,
only the first overload invalidates a caller's existing element borrows.

The forwarding syntax names one complete parameter pack or (as of Step 14)
each reference parameter in declaration order. Direct reference bindings and
arithmetic value conversions are supported. The checker can verify member
initializers and bodies for records with only arithmetic fields and no bases.
Owners still need an audited representation. User-defined argument conversions,
by-value class copies, omitted default arguments and new stored-borrow
representations require additional effects and are rejected.

### Step 14: construction before relocation

The order of two operations explains why the following works, unlike the
`variant` example above:

```cpp
std::vector<int> v{42};
v.push_back(v[0]);                 // OK
int& old = v[0];
int& fresh = v.emplace_back(old);  // OK
++fresh;                           // OK
++old;                             // error: growth may have relocated it
```

[libc++'s slow path](../libcxx/include/__vector/vector.h) constructs the new
element in the new buffer **before** relocating the old elements. The fast
path also constructs the new element but skips relocation. Its trusted
contract, with macro spellings and the default allocator condition omitted:

```cpp
template<class... Args>
[[clang::lifetime_checked(trusted,
    constructs(this.elements, args...),
    relocates(this.elements, relocation_source),
    from(this.elements))]]
T& emplace_back(Args&&... args);
```

`push_back` delegates to `emplace_back` and discards the result. Its argument
category matters for overload resolution: `push_back(v[0])` passes `const T&`,
while `emplace_back(v[0])` passes `T&`.
Neither operation promises that the old loans survive. The result is bound
after the possible invalidation. There is no capacity tracking.

`relocation_source` is an alias template supplied by the library.
For [this relocation loop](../libcxx/include/__memory/uninitialized_algorithms.h),
libc++ uses the result type of `move_if_noexcept` with exceptions enabled
and `T&&` otherwise. The checker instantiates the alias only at the call,
selects the corresponding constructor using the same rules as insertion, and
checks cleanup of the old elements. It requires this proof even when an
implementation might optimize relocation to a byte copy. No allocator or
copy-versus-move policy is built into Clang.

One representative old element sufficed in Step 14 because it admitted only
arithmetic types and nonpolymorphic records with arithmetic fields, no bases,
no owned descendants and no stored loans. A nontrivial destructor needs a
local destruction contract. Insertion can have effects through forwarded
arguments; it cannot invalidate its own destination. Relocation of nested
owners needs a transfer model: a copy followed by destruction may retire a
separate allocation that a move would preserve. Custom allocators, general
reentrancy and exceptional continuations are still out of scope.

See the [header-free relocation policies](../clang/test/SemaCXX/lifetime-place-relocation.cpp)
and [vector tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-append.verify.cpp).
The [visitor tests](../libcxx/test/libcxx/utilities/variant/lifetime-place-sets.verify.cpp)
also propagate relocation through a single possible arm.

### Step 15: project the actual call

A one-call wrapper needn't repeat its callee's contract. Both overloads of
`push_back` are now checked forwarders, not trusted storage primitives:

```cpp
[[clang::lifetime_checked(effects_of)]]
void push_back(const T& x) { emplace_back(x); }

[[clang::lifetime_checked(effects_of)]]
void push_back(T&& x) { emplace_back(std::move(x)); }
```

There is deliberately no expression inside `effects_of`. The checker uses
the call in the instantiated body, after overload resolution. It records the
selected function and which input supplies each argument (including the
receiver). At a checked call it substitutes those places into the target's
contract, following chains of forwarders. This preserves preconditions,
possible invalidations, and the exact origins of a forwarded result. Here it
also inherits the allocator restriction and element checks. No call is made
a second time and a wrapper can't confer a contract on an unchecked target.

The [header-free tests](../clang/test/SemaCXX/lifetime-place-projection.cpp)
exercise reordered arguments, ref-qualified inputs, chained projections,
and a result narrower than the default. Only a direct call or `return` of a
direct call is supported. Parameters are references, not writable handle
slots. Qualification adjustments, reference casts and trusted single-input
reference adapters with just `from(x)` (including `move` and `forward`)
can change overload selection without changing the supplied place. An extra
statement, an effectful adapter, a default argument or a local copy requires
a different proof. Cycles and missing targets fail at use.

The other duplicate was the exception-dependent relocation policy. The
[actual loop](../libcxx/include/__memory/uninitialized_algorithms.h) now casts
the old element to `__relocation_source_t<T>`, the very alias named by
`relocates`. A policy can live in the owner or its enclosing namespace.
[Runtime counts](../libcxx/test/libcxx/containers/sequences/vector/relocation-source.pass.cpp)
check the implementation independently of the compile-only tests. In a
scratch build, forcing only that alias to `T&&` both changed the counts and
made the checker reject an unchecked move previously avoided by copying.

This removes the repeated decision, not the entire trusted boundary.
`emplace_back` still describes construction, possible relocation and the
fresh result explicitly. Its branching storage algorithm is not a single
forwarded call. In particular, `effects_of` is not a license to scan a body
for one interesting call and ignore the others.

### Step 16: infer ordinary definitions

Inside a checked namespace or class, or with `-flifetime-checking`, omit
the function attribute to infer the effects of a visible definition. Use
`-Rlifetime-contract` to see the summary. For example:

```cpp
void before(V& v, int& x) { ++x; v.clear(); }
// destroys(v.elements)
void after(V& v, int& x) { v.clear(); ++x; }
// destroys(v.elements), survives(x, destroys(v.elements))
```

`survives` is inspection notation, not an attribute. It tests whether the
particular kill retires that loan. For an `int&` into the vector, this fails.
An explicit `disjoint(x, v.elements)` suffices, but is stronger in general:
a reference to the vector itself survives retirement of its elements.

- A definite stale use is still diagnosed in the body. When two symbolic
  inputs might alias, attach the possible invalidation to the current loan.
  A use on a path carrying that loan exports a survival requirement. A fresh
  binding doesn't inherit a kill that preceded it. Merging this information
  with the slots at joins and loop back edges matters even when the origins
  themselves don't change.
- Compose kills, survival requirements, explicit separation and sequence
  requirements, and result origins at callers. Distinct local objects can't
  be made members of the same sequence by inventing a caller precondition.
  Recursive inference is rejected; use a fixed interface to break the cycle.
- A function-level contract remains fixed. In particular a bare
  `[[clang::lifetime_checked]]` on a function is not equivalent to a marker
  on its enclosing scope. `external` declarations still use signature-based
  defaults. Explicit `trusted` primitives are assumptions, not body proofs.
  Destructors and handle constructors retain their separate representation
  checks. General stored writebacks and callback protocols are not inferred.

The [deduction tests](../clang/test/SemaCXX/lifetime-place-deduction.cpp)
cover methods, non-void wrappers, returns, control flow and inspection. The
[variant tests](../libcxx/test/libcxx/utilities/variant/lifetime-assignment.verify.cpp)
include Peter's `f1` and `f2`: both `emplace<0>()` and `emplace<1>()` retire
all possible old alternatives. The subsequent `++x` therefore requires that
`x` survive both kills, regardless of which new alternative is created.

### Step 17: assignment or replacement

Consider `Var = std::variant<int, std::vector<int>>`. The four wrappers take
`(Var& v, int& x)` and end with `++x`. Each inferred contract requires `x`
to survive each of the following **possible** destructions:

| Wrapper | First statement | Regions that may be destroyed |
|---|---|---|
| `f1` | `v.emplace<0>();` | `v.alternatives[0]`, `v.alternatives[1]` |
| `f2` | `v.emplace<1>();` | `v.alternatives[0]`, `v.alternatives[1]` |
| `f3` | `v = 5;` | `v.alternatives[1]` |
| `f4` | `v = std::vector<int>();` | `v.alternatives[0]`, `v.alternatives[1].elements` |

If `v` already holds the target alternative, [variant.assign] assigns to the
existing object. Otherwise it constructs a new one. Therefore `f3(v, n)`
can assign 5 and increment the same contained integer to 6. `f4(v, i)` with
an independent integer preserves a reference to the contained vector but not
one to its old elements. `f2` makes no such promise about the vector object.

The [libc++ contract](../libcxx/include/variant) for direct replacement uses
`I` from the selected specialization. Omitting macros and constraints:

```cpp
[[clang::lifetime_checked(trusted,
    one_of((assigns(this.alternatives[I], arg)),
           (destroys(others(this.alternatives[I])),
            constructs(this.alternatives[I], arg))),
    from(this))]]
variant& operator=(Arg&& arg);
```

`others` selects every other index of that ownership pack. `one_of` starts
all arms with the same loans. The checker tests each arm's preconditions,
unions possible kills, joins the resulting states and applies the common
return origin. It doesn't assume an active index. The second arm can
invalidate the forwarded source: `v = w[0]` is rejected when `w` is the
contained vector. The first arm selects the actual assignment operator with
Sema; the constructor needn't have the same effects. See the [independent
storage test](../clang/test/SemaCXX/lifetime-place-assignment.cpp).

At Step 17, move construction and assignment conservatively invalidated
source loans. Step 18 refines that rule for independent owners. Move
assignment still destroys the destination's old elements. A converting
variant assignment that might construct an intermediate temporary and then
move it needs a third operation and has no contract yet. Copying the variant
itself, hidden argument conversions, and exceptional continuations are outside
this experiment.

### Step 18: storage identity across moves and swaps

The representation and the operation make **different** promises. `disjoint`
on `owns` says the region is separately allocated. An operation must also
promise to hand over that allocation without ending its elements' lifetimes.
For example, the [vector contracts](../libcxx/include/__vector/vector.h)
for the default allocator are equivalent to:

```cpp
[[clang::lifetime_checked(trusted, transfers(src.elements, this.elements))]]
vector(vector&& src);
[[clang::lifetime_checked(trusted, transfers(src.elements, this.elements), from(this))]]
vector& operator=(vector&& src);
[[clang::lifetime_checked(trusted, exchanges(other.elements, this.elements))]]
void swap(vector& other);
```

`std::move` still just supplies a reference. When the selected operation
transfers storage, the checker renames the allocation in every live loan to
its new owner, preserving the rest of the path. This is a representation of
storage identity, not a persistent ID for each runtime allocation. References
to the old owner itself don't follow the allocation. Reusing that owner
creates no aliases to the transferred storage. A swap exchanges both names
simultaneously. Assignment kills old destination loans **before** the rename;
self-move conservatively invalidates them, whereas self-swap is a no-op.

```cpp
std::vector<int> a{42};
int& x = a[0];
std::vector<int> b(std::move(a));
a.clear();
++x;       // OK
b.clear();
++x;       // error
```

Step 18 initially required individually identified local owners. Step 20
adds conditional and cross-function flows. When moving one unknown member of
a collection, the checker still must not silently move all siblings.
See the [generic tests](../clang/test/SemaCXX/lifetime-place-transfer.cpp)
and [libc++ tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-transfer.verify.cpp).

### Step 19: relocating an owner vs transferring the whole collection

```cpp
std::vector<std::vector<int>> rows;
auto& row = rows.emplace_back(3, 42);
int& x = row[0];
rows.emplace_back();
++x;         // OK: the inner allocation was transferred
row.clear(); // error: the row object itself may have moved
```

`rows.reserve(n)` and `rows.emplace_back(...)` use the same relocation
proof. The checker asks which constructor the library selects for an old
row. A trusted transfer of the row's sole, separately allocated region to
the corresponding region of its successor justifies `invalidates(rows.elements)`.
This retires each row object but spares the storage below it. Copying the row
instead would not establish that guarantee, even with `disjoint`. A later
`rows.clear()` still retires both levels. `-Rlifetime-contract` shows this
distinction at wrapper boundaries.

```cpp
std::vector<std::string> words;
auto& word = words.emplace_back("hello");
char& c = word[0];
words.emplace_back();
++c;         // error: the characters might have been inline
```

[The string contract](../libcxx/include/string) declares `owns(characters, CharT)`
without `disjoint`, and invalidates rather than transfers on move. The
relocation summary is `destroys(words.elements)`. The same answer applies to
128 characters: a particular heap representation isn't a portable promise.
In contrast, **moving the outer vector** transfers its entire allocation.
No string is moved, so even a short string's characters survive that operation.

The current string slice is `char` with standard traits and allocator. The
checker can pass string literals to constructor overload resolution, including
array-to-pointer decay. A trusted cleanup of opaque storage (such as a string's
union) covers the representation but not arbitrary owned element destructors.
See the [nested tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-nested.verify.cpp)
and [copy-vs-transfer control](../clang/test/SemaCXX/lifetime-place-relocate-owner.cpp).

### Step 20: where can the allocation be now?

```cpp
void maybe_move(V& a, V& b, bool c) {
    if (c) b = std::move(a);
}
// -Rlifetime-contract:
// destroys(b.elements), disjoint(a, b),
// storage(a.elements -> a.elements | b.elements)
```

The name on the left describes the **entry allocation**. The names on the
right describe possible owners at normal exit. `storage` is inspection
notation, not an annotation. The old contents of `b` might have been
destroyed, while `a`'s old allocation survives on both paths. A caller can
still use `int& x = a[0]` after `maybe_move(a, b, c)`. Clearing either
possible owner before using `x` again is rejected. If both arms transfer to
different destinations, clearing `a` is safe instead.

The checker puts a representative loan for each input region in the same
state as ordinary loans. It follows moves, swaps, joins and loop back edges.
At every exit we ask whether the loan died, is about to die with a local, or
is held by an input owner. This distinguishes `b = std::move(a); a.clear();`
from `b = std::move(a); b.clear();` without exporting the operation sequence.
The former doesn't destroy `a`'s entry allocation; the latter does. A swap
written with three moves through a local also yields a simultaneous exchange.

The exported form is limited to inferred void functions taking mutable
references to independent owners of one separately allocated arithmetic
region and optional arithmetic values. The checker infers pairwise separation
for these inputs when tracking a transfer. Other interfaces conservatively
invalidate loans at the boundary. Alternatives are **not correlated** with
later tests of `c`. A selected source or destination can itself have multiple
possible places; over 64 pairs the checker falls back to invalidation.

A trusted `one_of` contract may also choose a transfer or ordinary kills,
for example when a runtime allocator policy decides whether to steal a
buffer. If one arm can destroy the source, its loans don't survive the join.
This is tested with a [header-free policy](../clang/test/SemaCXX/lifetime-place-conditional-transfer.cpp),
not a claim to support arbitrary allocator hooks. The [vector tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-transfer.verify.cpp)
exercise default-allocator moves. There is still no proof of bounds, the
current capacity or the validity of a saved past-the-end iterator.

### Step 21: containers of borrows

```cpp
std::string text = "hello";
std::vector<std::string_view> views;
views.push_back(text);
auto& slot = views[0];
auto copy = slot;
auto& ch = slot[0];
views.clear();
// copy and ch still refer to text. slot is dead.
```

A view stored in an owned region has **two** dependencies. The reference to
its slot depends on `views.elements`; its payload borrows `text.characters`.
Copying the view or borrowing a character through it sheds the slot dependency.
The converse matters too: `text.clear(); use(views[0][0]);` is rejected even
if the program first looks inside `views` *after* clearing `text`.

The checker stores the result of the selected handle constructor or conversion
in the ordinary loan state. This includes `string`'s conversion to `string_view`,
`span<int>` construction from a vector, and trivial copies of those views.
Outer relocation invalidates slot references, not the stored origins. `clears`
promises that a region becomes empty, a stronger postcondition than the
may-effect `destroys`. It can discard stale descriptors without reading them.

This experiment starts with one conservative union of the stored origins per
local collection. It requires trivial relocation of the handles and a tracked
owner. It doesn't grant general permission to move a container of borrows,
write through a reference to a slot, or index out of bounds. See the
[generic test](../clang/test/SemaCXX/lifetime-place-stored.cpp) and
[libc++ tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-views.verify.cpp).

### Step 22: storage effects across calls

```cpp
void remember(std::vector<std::string_view>& out, std::string const& s) {
    out.push_back(s);
}
// -Rlifetime-contract:
// invalidates(out.elements), survives(s.characters, invalidates(out.elements)),
// stores(out.elements, s.characters)
```

The last clause names a dependency that **persists after the call**, not a
returned value. The argument's referent must survive relocation. A caller can
append a temporary string, but on full-expression exit its characters expire
and poison the stored loan. A `string_view` argument instead contributes
`sv.characters`, and a string literal can contribute static storage.

At each normal exit the checker verifies the newly stored loans against
an explicit `lifetime_checked(..., stores(out.elements, s.characters))` or
infers their origins. Sources accumulate across alternatives. Writing a local
into caller-owned storage and leaving it there fails; clearing the collection
before returning can discharge the obligation. `clears(out.elements)` is a
must-effect: **all** exits must have discarded the entry contents. Merely
permitting destruction is not a promise that old entries have disappeared.
An inferred relay substitutes its own parameters and republishes the effect.

A sink parameter can have an unknown incoming prefix. The checker can append
without reading it, but it rejects a read it cannot resolve. In particular,
appending a single known view doesn't prove all earlier views have that origin.
This is a model of direct owner regions, not arbitrary containers behind
untracked pointers or member paths.

### Step 23: which stored view?

```cpp
std::string a = "first", b = "second";
std::vector<std::string_view> views;
views.push_back(a);
views.push_back(b);
a.clear();
use(views[1][0]); // OK
use(views[0][0]); // error
use(views[i][0]); // error if i is unknown
```

An owner can declare `empty(this.elements)` on construction. `appends` has
the construction obligations of `constructs` and additionally promises the
new entry goes at the end. `from_at(this.elements, n)` identifies a pure
element accessor; `first` and `last` select the endpoints. These clauses
live in [libc++](../libcxx/include/__vector/vector.h), not a recognition rule
for `vector` in Clang.

The state keeps up to 16 individual view loans, not a single global lifetime
for all the characters. Source expiry and ownership transfer visit each loan.
Equal-length branches merge by position. Different lengths, opaque effects
that might change the order, or exceeding the limit collapse to a union.
A dynamic read also consults the union without discarding the known positions.
None of these rules establish that an index is in bounds.

For one output parameter, if every exit appends the same number of views,
the inferred `stores` summary retains their order. Two calls to `remember`
can therefore replace the two calls to `push_back` above. A handwritten
`stores` bound alone doesn't promise an exact append count. Similarly,
`if (flag) out.clear();` cannot justify forgetting the old loans **or**
assuming the next append lands at the old length.

A trivial assignment through a direct local accessor, `views[0] = b`, can
replace a stale descriptor without reading its old referent. With an unknown
index the checker adds the replacement as a possibility for every entry.
Saved references to the descriptor slots are conservatively invalidated by
a write; detached copies and character references keep their original loans.
Mutation through an alias, general erase, and permutations are not yet modeled.

### Step 24: classic iterator-pair algorithms

`[[clang::lifetime_checked(infer)]]` opts a library template into inference
on demand: a checked call needs a checked specialization, but instantiating
an algorithm on an unsupported iterator in legacy code doesn't opt that code
into checking. Try `-Rlifetime-contract -Wsystem-headers` to see the internal
specializations too.

For ordinary vector iterators, the [actual fill implementation](../libcxx/include/__algorithm/fill.h)
derives `same_sequence` from subtraction in its random-access dispatch.
The selected `__fill_n` loop verifies that writing each element doesn't
retire the sequence. [count](../libcxx/include/__algorithm/count.h) derives
its pairing from the loop comparison, following `__invoke` through the
identity projection. Neither algorithm has a handwritten pairing clause.

The optimized paths of `find`, `equal` and `copy` are still trusted for raw
arithmetic pointers and their libc++ iterator wrappers. `find` additionally
requires an arithmetic search value. Equality of two ranges requires two
independent pairs, **not** all four positions in one sequence. `find` returns
an input position; `copy` returns an output position. These checks say
nothing about endpoint ordering, overlap restrictions or destination capacity.
See the [template tests](../clang/test/SemaCXX/lifetime-place-infer-template.cpp)
and [algorithm tests](../libcxx/test/libcxx/algorithms/lifetime-pairs.verify.cpp).

### Step 25: callbacks in the actual loops

The classic [for_each](../libcxx/include/__algorithm/for_each.h) and
[unary and binary transform](../libcxx/include/__algorithm/transform.h)
templates also use on-demand inference. Bind the parameters of the selected
lambda call operator (including a generic specialization) to the actual
loans for reference arguments. Arithmetic arguments passed by value are
local copies. A terminal scalar return is checked as part of the callback,
not as a return from the enclosing algorithm. Returning the same trivial
closure by value preserves its actual capture bindings.

```cpp
std::for_each(v.begin(), v.end(), [&](int& x) {
    ++x;
    ++v.front(); // mutable alias, no invalidation
    w.clear();   // OK for an independent w; the caller sees the kill
});
std::transform(v.begin(), v.end(), v.begin(), [](int x) { return x * 2; });
```

Changing `w.clear()` to `v.clear()` fails because the loop still increments
its iterator. Invalidating the output in `transform` fails even earlier:
the assignment needs the output position **after** the callback. The
checker derives these requirements from uses and back edges, not from an
algorithm-specific prohibition on aliasing. See the [tests](../libcxx/test/libcxx/algorithms/lifetime-callbacks.verify.cpp).
This slice requires trivial lambda lifecycle, supported reference captures,
arithmetic callback inputs and void or arithmetic results; no general callable
erasure or arbitrary early returns inside the callback.

### Step 26: projecting output assignment

```cpp
using Strings = std::vector<std::string>;
using Views = std::vector<std::string_view>;

void collect(Strings const& src, Views& dst) {
    std::copy(src.begin(), src.end(), std::back_inserter(dst));
}
```

The inferred contract includes `invalidates(dst.elements)` and
`stores(dst.elements, src.elements.characters)`. Both the input sequence and
the source characters must survive insertion. No annotation on `collect`
mentions an allocator, a conversion or a callback.

The [copy contract](../libcxx/include/__algorithm/copy.h), with the domain
restriction omitted, is now:

```cpp
[[clang::lifetime_checked(trusted, same_sequence(first, last),
                         writes(out, first), from(origin(out)))]]
```

`writes` describes zero or more assignments with lifetime-neutral iterator
access and advancement. The library promises that dereferencing the two
positions yields lvalues designating their respective loans. The checker
asks Sema to resolve `*out = *first`, **not** just `operator=(T const&)`.
It binds the two dereferences to the actual places, checks any argument
conversion and applies the selected operation until the loop state stabilizes.
Both positions must remain usable for another iteration. In particular,
writing through an inserter for the input itself can retire the next input
position. There is no corresponding requirement that every mutable output
be disjoint from every mutable input.

[back_insert_iterator](../libcxx/include/__iterator/back_insert_iterator.h)
borrows the container object, not its current elements. Its assignment
operators are checked `effects_of` forwarders: a call through the sole
representation pointer followed by `return *this;`. The checker follows that
loan through `push_back` to `emplace_back`. For `collect`, the inserted view
carries the result of the input string's conversion operator. Clearing the
strings invalidates the stored targets, not the view slots. Moving the entire
source buffer can instead preserve the character loans. As the algorithm can
write an unknown number of entries, the stored origins are joined, not paired
with individual source indices.

This does not verify the optimized dispatch or arbitrary output proxies.
The library restricts `copy` to arithmetic positions or audited arithmetic
and string inputs with default-allocator vector inserters. See the
[header-free sink](../clang/test/SemaCXX/lifetime-place-writes.cpp) and
[libc++ tests](../libcxx/test/libcxx/algorithms/lifetime-output.verify.cpp).

### Step 27: reading a caller's stored views

```cpp
using Views = std::vector<std::string_view>;
std::string_view first(Views const& v) { return v.front(); }
// reads(v.elements[0]), from(origin(v.elements[0]))
std::string_view const& first_ref(Views const& v) { return v.front(); }
// reads(v.elements[0]), slot(v.elements), from(origin(v.elements[0]))
```

The comments are `-Rlifetime-contract` output, not required syntax. A
visible reader adds the selected payload as a symbolic input. Its caller
looks up the actual stored loan, or forwards the obligation through another
reader. `reads` also checks calls that return only a character by value. A
fixed index selects one tracked entry; `last` selects the last and `*` takes
the conservative union. A kill before the first read can invalidate this
otherwise hidden input, so the unknown prefix carries preceding kills.

Returning the slot itself adds a second dependency. Clearing `v` invalidates
`first_ref(v)`'s result, but neither a copy from `first(v)` nor a reference
to a character obtained through `first_ref(v)`. Destroying the character
source still invalidates all three. The checker rejects returning a slot of
a local collection and doesn't guess positions after changing an unknown
incoming prefix. See the [read tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-read-views.verify.cpp).

### Step 28: returning a fresh owner with borrowed contents

[split.cpp](../examples/place-sets/split.cpp) implements both tokenizers with
one template. It constructs each part from `input.substr(0, pos)`. A view
copies the loan; a string copies the characters. Neither wrapper has a
handwritten lifetime contract.

```cpp
auto a = split(s, ',');      // stores(result.elements, input.characters)
auto b = split_copy(s, ','); // none
s.clear();
use(b[0][0]); // OK
use(a[0][0]); // error
```

The result has its own allocation and an independent summary of the loans
inside it. Returning a named local requires an audited move that transfers
that allocation, even if NRVO is enabled. Returning another call's prvalue
binds its fresh result directly to the destination. Every normal return must
justify every stored target. A local string backing a returned token fails
in the function; a temporary supplied by the caller expires at the end of
the caller's full-expression. A literal has static storage.

Moving or swapping two tracked local view collections moves the stored
origins and the references to the slots, not the external characters.
Unknown incoming collections, custom ownership transfers, and general
aggregate results are outside this slice. See the [result tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-results.verify.cpp).

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking \
    -Rlifetime-contract -fsyntax-only examples/place-sets/split.cpp
# Add -DBAD_SPLIT for the intentionally invalid cases. Never run those.
```

### Step 29: borrowed ranges and the lifetime behind a view

`borrowed_range` answers a different question from the place-set checker.
The [runnable example](../examples/place-sets/borrowed.cpp) uses a single
iterator type with two different outcomes:

```cpp
using View = std::span<const int>;
std::vector<int> v{1, 2, 3};
auto i = std::ranges::find(View{v}, 2);
auto j = std::ranges::find(View{std::vector{1, 2, 3}}, 2);
use(*i); // OK
use(*j); // error: the temporary vector is gone
```

Both temporary spans are gone. The element storage is alive in only the
first case. An immediate dereference in the full-expression that created
`j` is fine. Passing the temporary vector **directly** to `ranges::find`
produces `ranges::dangling`, not an iterator, by ordinary library rules.
No flow fact changes overload selection or the deduced return type.

The implementation checks stateless function objects and infers the actual
member-access `ranges::begin` and `ranges::end` wrappers. That yields a
projection into an owner's elements for a vector but the incoming origin for
a span or string view. A `ref_view` from `views::all(v)` holds the vector
object itself: after a clear it can obtain fresh iterators. Its *old* iterators
are still invalid. For `find` the optimized unwrapping helper is trusted only
for audited arithmetic positions, matching sentinels and identity projection.
For `find_if`, the loop and predicate are checked; a `break` edge closes its
local lifetimes and joins the exit, not the next iteration. The optimizer's
valid-range assumption has a restricted trusted contract. None of these
mechanisms proves success of a search or iterator bounds.

See the [header-free test](../clang/test/SemaCXX/lifetime-place-range.cpp),
[libc++ tests](../libcxx/test/libcxx/algorithms/lifetime-borrowed-range.verify.cpp)
and [demo instructions](../examples/place-sets/README.md). This is not a
model of arbitrary lazy adaptors: a filter or transform iterator can depend
on the parent view and its stored callable in addition to the underlying
range. The eager tokenizer in Step 28 is not `views::split`.

### Step 30: a handle can depend on its parent

```cpp
std::vector<int> v{1, 2, 3};
auto even = [](int i) { return i % 2 == 0; };
auto i = std::views::filter(v, even).begin();
++i; // error: increment needs the predicate in the dead view
```

Step 30 used `anchored(this)` to return a child carrying the source **and** a
dependency on the receiver's actual storage. Step 41 replaces it with named
result components. Unlike a borrow of a descriptor slot, this
dependency survives copying the child. A reference obtained by dereferencing
while the parent is alive needs only the element. A temporary span's iterator
doesn't acquire a parent dependency at all.

The trusted `observes(range, pred)` boundary is limited in libc++ to direct
calls on default-allocator scalar vector lvalues. Check the captureless unary
predicate's single return expression for lifetime effects. `bound(this)`
requires evidence of that check before using the adapter. Pin the base
allocation even before the first cached `begin`, and reject exporting an
unmodeled callable environment. This doesn't model every valid use of a filter.

### Step 31: the lifetime of a lazy result

```cpp
std::vector<int> indices{0, 1}, values{10, 20};
auto view = std::views::transform(indices, [&](int n) -> int& { return values[n]; });
auto i = view.begin();
int& x = *i;
```

`maps(range, fn)` keeps the source and the actual closure bindings. The
child borrows the parent too. `yields(this)` checks the projection at the
**read**, not at adapter construction: refilling `values` gives the next
read a fresh loan and does not revive `x`. Clearing `indices` instead
invalidates `i`, not `x`. A reference obtained by immediately dereferencing
a temporary pipeline survives that pipeline; saving the iterator does not.

Direct two-argument transform on a default-allocator scalar vector admits
single-expression unary lambdas with matching arithmetic inputs, arithmetic
values or references as results and the existing reference captures. No
invalidation during the projection, implicit element conversion, unknown
callable environment or general parent-dependent return is assumed safe.
Step 48 extends both the elements and the results.

### Step 32: a lazy tokenizer

```cpp
auto split(std::string_view s) {
    return s | std::views::split(',')
             | std::views::transform([](auto r) { return std::string_view(r); });
}
```

The [runnable example](../examples/place-sets/lazy.cpp) infers
`from(s.characters)`. The pipeline itself depends on the characters. Its iterator
also needs a living parent. Each subrange produced by `split_view` is a
pair of underlying positions, so the result depends only on the characters
(the former `detached(this)` primitive was removed in Step 41).
`auto token = *split(s).begin()` is valid after the semicolon for a live `s`;
`auto i = split(s).begin()` cannot be used after the semicolon.

The libc++ boundary admits `string_view` with a character delimiter (also
the two-argument form) and an optional captureless transformation of the
resulting tokens. `partial()` binds a scalar or a lambda. `compose()` says
that `x | f(a)` means `f(x, a)` (Step 48), so a pipe is supported exactly
when the direct call is. A captureless projection can cross a return boundary;
check its single instantiated unary body at dereference. The range constructor
of `string_view` requires C++23. This does not check arbitrary pipes, custom
patterns, or every operation on `subrange`.

### Post-32 adversarial review

Three failures reproduced in compile-only tests:

* A projection taking a different handle by value could run an unchecked
  converting constructor before the lambda. A scratch conversion cleared a
  global vector while the checker inferred no effects. `yields` now checks
  the selected parameter against the actual argument type supplied by the
  adapter, and checks the conversion as well as the body.
* Joining a known iterator with an opaque parameter of the same type could
  index a missing capture array in one branch order. Keep evidence only if
  present on both paths and reject invoking the unresolved projection. Test
  both orders. An unknown capture is not an empty capture.
* A trusted virtual implementation was being mistaken for a promise about
  all overrides. Reject open dispatch, including calls with no visible
  derived types. Qualified calls and final targets can use the direct contract.

The probes also covered post-move cursors, returns through destroyed parents,
references to by-value parameters, captured locals, iterator assignment and
escaping tokens. These tests are not an exhaustive audit of trusted code.

### Step 33: moving a table with views into itself

```cpp
template<class Storage>
struct Table {
    Storage contents;
    std::vector<std::string_view> fields;
};
```

[table.cpp](../examples/place-sets/table.cpp) indexes one comma-separated
row (no quoting or escaping). The unannotated indexing loop infers
`stores(fields.elements, row.characters)`, just as if `fields` were an
independent local. At the call, both the collection and the characters
are fields of the same object.

```cpp
Table<std::vector<char>> a{{'x', ',', 'y'}, {}};
index_row(a.fields, {a.contents.data(), a.contents.size()});
auto b = std::move(a);
a.contents.clear();
char good = b.fields[1][0];
b.contents.clear();
char bad = b.fields[1][0]; // error
```

Replace the storage with `std::string` and the first read can already
dangle. Its move can retire the original characters; transferring the
collection does not repair stale views. A sibling view of a string literal
is unaffected. The checker need not classify a type as self-referential:
it applies the member constructors selected by the implicit move in order,
while the stored loans participate in ordinary invalidation and transfer.
When the fields are declared in reverse order the loan moves *first* and
is invalidated in its new home.

A separate `-O2` address probe on this libc++ recorded the descriptor and
character addresses as integers before the move, then compared only the new
owner's addresses. Descriptor storage stayed put in all three cases. Character
storage stayed put for `vector<char>` and a 1024-character string, but not
for `"red"`. The observed long-string behavior is **not** a guarantee used
by the checker. No dangling view was read.

This step covers local, explicitly list-initialized aggregates of direct
single-region owners with at least one collection of borrowed handles, and
their implicit memberwise move construction. Collections are keyed by field,
not merely by type. It doesn't infer custom copy/move implementations,
aggregate assignment, nested product returns or a self-referential invariant
on arbitrary incoming objects. Multi-argument emplacement of a borrowed
handle remains unsupported; construct the view before inserting it.

### Step 34: copying the same table

`auto b = a;` copies the characters **and** the descriptors, but copying a
descriptor does not change the characters it points at. For both character
storage types, clearing `a.fields` or `b.contents` leaves `b.fields[0]`
usable; clearing `a.contents` does not. Reassigning the copied view to
`b.contents` before the clear repairs it. Moving `a` into a third table can
also transfer the storage on which the copy depends.

The initial `copies(src.region)` contract covered a single region of
scalars or trivial handles. The destination gets independent slots with
the same payloads, including per-position information; no allocation
loans are renamed. Steps 43–45 extend this to delegated element operations,
assignment, and copies of incoming collections.

### Step 35: the returned object is also a borrow source

The free `parse` in [table.cpp](../examples/place-sets/table.cpp) now accepts
`string_view`, assigns its characters into a local table, indexes the local
copy, and returns the table. The summary is:

```text
stores(result.fields.elements, result.contents.elements)
```

The right-hand `result` is essential. At the call, substitute the actual
return destination for **both** occurrences. Two calls produce independent
tables. A temporary input can die immediately. A temporary table keeps its
tokens alive only until the end of the full-expression. Mixed results may
also have descriptors that still borrow an argument.

For a named local, check the actual non-elided special members, even when
NRVO is available. A table returning views of its own `string` fails that
check. Direct prvalue forwarding populates the caller's destination without
an extra move. The trusted forward-iterator `assign` slice requires audited
scalar positions in one sequence, separate from the destination storage.
The checker doesn't prove range bounds or contents.

### Step 36: a checked representation invariant

```cpp
class [[clang::lifetime_checked(stores(fields.elements, contents.elements))]] Table {
    std::vector<char> contents;
    std::vector<std::string_view> fields;
public:
    std::string_view operator[](unsigned i) const { return fields[i]; }
    // ...
};
```

The getter infers `from(this.contents.elements)`. Returning a reference to
one of the views would add `slot(this.fields.elements)`. The annotation
restricts all the collection's loans at checked boundaries; it doesn't assert
that a particular slot exists. Constructors have to establish the relationship.
Checked calls have to prove it before using it, and definitions must restore
it on every normal exit. An opaque reference can't be substituted for a
verified representation.

[checked-table.cpp](../examples/place-sets/checked-table.cpp) rebuilds the
index on copy and assignment. Compare the plain table from Step 34: its
memberwise copy could borrow the original, but that would contradict this
class's getter. A populated memberwise copy is therefore rejected even before
the original dies. An invalidating reparse also retires previously returned
tokens.

See the [design review](place-sets-invariants.md) for the exact limits, the
distinction between a `stores` effect and an invariant, and the next test:
iterators versus references across rehash.

### Step 37: owner results use ordinary construction

A by-value owner has its own result object. Its regions are implicit in the
return type, so `-Rlifetime-contract` no longer prints `fresh`. This isn't
a promise to allocate: a move can give an existing allocation a new owner.
The interesting clauses describe exceptions to independence, including
retained borrows (`stores`) and flows of existing storage (`storage`).

`return v;` for `const vector<int>& v` checks the selected copy constructor,
just like `vector<int> tmp = v;`. `return {};` and `return {1, 2, 3};` use
their selected constructors too. Unsupported constructors still fail closed,
and the metadata for borrowed elements is still required at normal exits.

### Step 38: the parameter is an owner too

For an inferred free function with one by-value owner of a single disjoint
arithmetic region and otherwise arithmetic value parameters, construct the
parameter in its own call-site storage. This uses the actual argument AST:
copying an lvalue leaves caller loans alone, while moving can transfer them
into the parameter. An entry-allocation witness accounts for destruction on
normal exit, even when the body never mentions the parameter. A reference to
an element of an expiring parameter cannot be returned.

This slice requires a verified destruction model. It doesn't assume an
order for a mutating argument against other potentially dependent arguments;
only simple independent scalar reads are admitted alongside it. In particular
this does not yet model arbitrary by-value records or owners of descriptors.

### Step 39: where did the input allocation go?

[Peter Dimov's examples](../examples/place-sets/owners.cpp) compare two
functions with the same body, `if (b) return v; else return {};`, and two
controls. For `V = std::vector<int>` the inferred summaries are:

| Definition | Summary |
|---|---|
| `copy_or_empty(V const& v, bool b)` | `none` |
| `value_or_empty(V v, bool b)` | `storage(v.elements -> result.elements \| destroyed)` |
| `pass(V v) { return v; }` | `storage(v.elements -> result.elements)` |
| `take_if(V& v, bool b)` returning `std::move(v)` or `{}` | `storage(v.elements -> result.elements \| v.elements)` |

`v` on the left is the **parameter after initialization**. Passing `a` to
`value_or_empty` copies it, so neither outcome affects old references into
`a`. Passing `std::move(a)` transfers its allocation to the parameter. On
one exit the parameter passes the allocation to the result; on the other it
dies with the parameter. An old loan must be safe on *both* exits. This
summary doesn't specialize on the value of `b`, even for literal `true`.

With `take_if`, on the other hand, the source is still alive if the function
returns an empty vector. The caller can keep using a saved reference until
**either** possible owner releases the allocation. Discarding the result
ends its lifetime at the semicolon. Unconditional relays substitute the
caller's actual destination, including another return slot. When storage
might be destroyed, the caller conservatively retires incoming loans;
a wrapper can therefore summarize the effect as destruction alone.

The checker tracks the entry allocation, not all future elements of the
same owner. Clearing and refilling a vector before returning it does not
revive a loan into the old generation. No result-storage flow is inferred
from a borrowed return type or from the spelling of `move` alone.

### Step 40: name dependencies, not types

```cpp
struct [[clang::depends_on(nodes, order), clang::sequence(order)]] Cursor {
    [[clang::points_into(nodes)]] int* current;
    [[clang::points_into(order)]] int* link;

    [[clang::returns_from(this.nodes)]] int& read() const { return *current; }
    [[clang::uses(this.nodes), clang::returns_from(this.nodes)]]
    int& peek() const { return *current; }
};
```

`read` requires both dependencies but only lends `nodes`. `peek` needs
only `nodes`. In an inferred body, reading a pointer mapped with `points_into`
infers the latter contract. The named dependencies are a product: each has
its own set of possible sources, validity, and sequence identity. Copies and
control-flow joins preserve that distinction. No C++ template argument,
overload, mangling, or runtime representation changes.

* **Representation:** `depends_on` introduces names. One dependency is its
  own sequence role; multiple names require an explicit `sequence` to use
  the generic comparison. `origin(h)` still works for a single dependency.
* **Preconditions:** absent a narrower `uses` clause, an explicit interface
  requires all dependencies of that input. A definition may not access one
  that it omitted. `same_sequence(first, last)` compares the selected roles,
  not all the dependencies or the identities of the handle objects.
* **Effects:** `invalidates` and `destroys` act on the underlying storage.
* **Postconditions:** `returns_from(nodes = m.nodes, order = m.order)` binds
  the components independently. For a same-type value result, `from(first)`
  preserves the full mapping. On the right of a named binding, `this` names
  the receiver object and `this.data` its dependency named `data`.

See the [header-free controls](../clang/test/SemaCXX/lifetime-place-dependencies.cpp).
The prototype supports named pointer representations and direct mappings,
not arbitrary nested products or storing multi-dependency values in collections.

### Step 41: replace parent-specific contracts

The filter and transform views and their iterators now declare named
dependencies. Ignoring the separate check of the predicate, filter `begin`
returns `from(elements = this.elements, parent = this)`. The second binding
uses the **object**, not what it depends on. A temporary view expires at the
end of the full-expression; copying its iterator doesn't extend that lifetime.

```cpp
auto i = std::views::filter(v, even).begin();
int n = *i; // OK for this implementation: uses(elements), from(elements)
++i;        // error: increment needs the predicate in the expired parent
```

In this libc++, dereferencing a filter iterator only dereferences its current
position. Likewise `split_view` already has both token endpoints. Requiring
only the corresponding component permits these reads; advancing still
needs the parent. Transform dereference really does invoke the parent's
callable, so the same shortcut would be wrong. There are no `anchored` or
`detached` operations left in the checker. The separate `slot` fact still
models references to descriptors: unlike a named dependency, the descriptor
address does not survive copying the descriptor.

The [rehash probe](place-sets-rehash.cpp) now contains a working third
contract. Both node and order are needed to use the old iterator, but the
reference already obtained from it needs only the node. This is a model of
the desired rule, not yet a contract on `unordered_map`.

### Step 42: show the dependency that failed

The [counter example](../examples/place-sets/dependencies.cpp) needs no
library. Its `get` definition infers `uses(this.value), from(this.value)`;
`full` needs both inputs, the default. `none` in a remark means **no
additional clauses**, not permission to access expired storage. Calling
`full` after the limit expires diagnoses `use of invalidated dependency
'limit'`. The checker checks an explicit `uses` bound against the body too.

libc++ now names the `elements` dependency on `span` and `__wrap_iter` and
`characters` on `string_view`. Generic algorithms don't need those names:
`std::fill` infers `same_sequence(last, first)` from subtraction, and a
`std::find` wrapper infers `same_sequence(first, last), from(first)`.
The identity of a selection is tracked per component: copying an iterator
selected by a conditional preserves the selected traversal; two independent
choices between the same possible traversals do not establish a pair.

### Step 43: copy the elements, not just the container

`copies(init)` on an initializer-list constructor means that the language
first builds the backing array, then each element is constructed from a
`const T&` into that array. The array expires; a copied view keeps its own
source, not the address of its array slot. For instance `vector<string_view>
v{a, b}` retains two independent dependencies on the characters of `a` and `b`.

For a same-type copy, this libc++ reads `*src.__begin_`: constness of the
vector qualifies the pointer, **not its pointee**. A runtime probe with both
overloads confirmed `T(const T&)` for lists and `T(T&)` for vector copies. The
latter can have lifetime effects on the source. (This step declared which one
with a second argument to `copies`. Step 46 removes it.) Checking the
selected operations replaces the arithmetic/string-view whitelist. It does not
make unchecked element constructors safe, or admit custom allocator hooks.

### Step 44: copying into an existing owner

`operator=(const vector&)` uses the same `copies(src.elements)`
contract as the constructor, plus `from(this)`. The list overload uses
`copies(init)`. In assignment, the contract also promises no action on exact
self-assignment. Otherwise, conservatively retire the old destination elements
and their descendants. This may reject a reference that survived capacity
reuse. Check the selected element assignment for a possibly reused prefix
and copy construction for a possibly new suffix. A reallocation can instead
construct every element. The [runtime probe](../libcxx/test/libcxx/containers/sequences/vector/copy-source.pass.cpp)
exercises the selected overloads with and without capacity reuse.

For trivial handles, replace the destination slots' contents, preserving the
sources and order of the copied descriptors. In `v = {v[1], v[0]}` the array
already holds both descriptors when the old slots are invalidated. The
[compile-only vector interface](../examples/place-sets/vector.cpp) shows the
contracts without libc++ macros.

### Step 45: copy a caller's descriptors

```cpp
using Views = std::vector<std::string_view>;
Views clone(const Views& src) { return src; }
void overwrite(Views& dst, const Views& src) { dst = src; }
```

`clone` infers `stores(result.elements, origin(src.elements[all]))` and
`reads(src.elements[all])`. Unlike an unknown index (one element), `[all]`
represents a snapshot of the entire input, possibly empty. Bind it before
applying any invalidation or clear. `auto r = src; src.clear(); return r;`
therefore works. A dead dependency in the input fails at the copy.

An unmodified snapshot preserves the caller's known positions through
relays. Appending to a symbolic copy, replacing an entry or joining different
snapshots drops that precision; the possible sources still participate in
escape and invalidation checking. This doesn't infer permutations, handle
an arbitrary partly modified unknown prefix, or correlate alias tests
across calls. Direct self-assignment is recognized; an inferred assignment
wrapper may require the input storage to survive replacing the output.

### Step 46: one kind of copy

`X(X&)` and `X(const X&)` doing different things isn't a distinction worth
a word in the library's contracts. `copies(src.elements)` now has no second
argument and no alias lookup. But the checker mustn't *assume* the harmless
overload either. It asks Sema to select the element operation from both
`const T&` and `T&`, and requires the same function:

```cpp
struct Odd { Odd(Odd&); Odd(const Odd&); };
void f(const std::vector<Odd>& v) {
    auto w = v; // error: element copy depends on whether its source is const
}
```

The selected function's effects are still checked, so a copy constructor
that invalidates something is modeled, not presumed innocent. An unconstrained
`template<class U> T(U&&)` is rejected too, since it wins for a mutable
source. A braced list always has `const` elements, so `copies(init)` needs
no such comparison and `vector<Odd>{a, b}` remains checkable. Assignment
applies the same rule to the element's `operator=` and its constructor.

### Step 47: construct from a range

`vector(from_range, r)` is a loop around `emplace_back(*first)`. So say
only where the elements come from:

```cpp
template<class R>
[[clang::lifetime_checked(trusted, copies(range))]]
vector(std::from_range_t, R&& range);
```

As with `writes(out, in)` in Step 26, this describes zero or more operations
that the checker still has to look at. Sema resolves `*range.begin()` by the
rules of a range-based `for`. Its type and value category select the element
constructor, and its value supplies the source. Nothing in the contract says
"reference", "const" or "view":

| Construction | Each element | Result depends on |
|---|---|---|
| `vector<string_view>` from `const vector<string>&` | `string_view` from `const string&` | the strings' characters |
| `vector<string>` from the same | `string(const string&)` | nothing |
| `vector<string_view>` from `const vector<string_view>&` | copy of a descriptor | whatever each source descriptor did |
| `vector<int>` from `span<const int>` | `int` | nothing |

An unannotated `Views view(const Words& w) { return Views(std::from_range, w); }`
infers `stores(result.elements, w.elements.characters)`. An rvalue range is
still read through an lvalue, so `vector(from_range, std::move(words))` copies
the strings. If the iterator yields a temporary, a stored dependency on it is
an error at the construction, not later: the temporary dies before the next
element is read, so no caller could ever use the result.

An owner range lends the elements of its one region. For a handle, check the
contracts of `begin()` and the iterator's `operator*`. libc++ unwraps vector
iterators into pointers, so nothing else in the program may have instantiated
that `operator*`. The checker instantiates it and checks its body too.

What's still trusted is the traversal: that `size`, `end`, `++` and `!=` do
nothing interesting. libc++ says so for vectors, spans and string views with
`__lifetime_range`, and only for the path which allocates once up front. The
input-only path really does call `emplace_back` and relocates as it goes. No
audited range uses that path, so it has no contract. A [runtime test](../libcxx/test/libcxx/containers/sequences/vector/copy-source.pass.cpp)
counts the moves in both. See the [header-free](../clang/test/SemaCXX/lifetime-place-range-construct.cpp)
and [libc++](../libcxx/test/libcxx/containers/sequences/vector/lifetime-from-range.verify.cpp) tests.

### Step 48: what does a lazy range yield?

```cpp
std::vector<std::string> words;
words.emplace_back("hello");
auto copies = words | std::views::transform([](const std::string& s) { return s; });

std::vector<std::string_view> a(std::from_range, words);  // OK
std::vector<std::string_view> b(std::from_range, copies); // error
```

The constructor's contract is still `copies(range)`. Neither line has any
special treatment. `*words.begin()` is an lvalue, so each view depends on
characters that `words` owns. `*copies.begin()` is a new `std::string`, which
dies before the constructor reads the next one:

```text
error: stored dependency refers to a temporary element of the range
note: each 'std::string' is destroyed before the next is read
```

The note points at the lambda. Change only its result and the answer changes:

| Projection of `const string& s` | Into `vector<string_view>` | Into `vector<string>` |
|---|---|---|
| `-> const string& { return s; }` | depends on `words` | independent |
| `{ return string_view(s); }` | depends on `words` | not valid C++ (explicit conversion) |
| `{ return s; }` | **error** | independent |
| `-> const string& { return other[0]; }` | depends on the captured `other` | independent |
| `-> string_view { return string(s); }` | **error**: transient storage in the lambda | not valid C++ |

These answers come from evaluating the lambda's body on the element that
the underlying iterator yields, at the read. The parameter's initialization,
the captures and the construction of the result are part of that evaluation.
A body that moves from its argument, or appends to a captured vector, isn't a
harmless read and is rejected. So is one the checker can't follow.

Two things became simpler for the library:

* `maps(range, f)` and `observes(range, pred)` take a range, like
  `copies(range)`. The checker knows whether that is an owner to refer to or a
  view to copy. An rvalue owner would have to be moved into the view
  (`owning_view`), which isn't modeled.
* `compose()` on `operator|` has the checker resolve `f(x, a)` for `x | f(a)`
  and apply that call's contract. This replaces `__lifetime_pipe`, a table
  of the supported left and right operands.

`transform_view`, `filter_view`, `ref_view` and `split_view` join vectors,
spans and string views in the audited `__lifetime_range`. For instance
`Views(from_range, s | split(',') | transform(to_view))` in an unannotated
function infers `stores(result.elements, s.characters)`.

Reviewing this found a hole. `views::all(words) | transform(f)` copies a
handle, but what that `ref_view` refers to is the vector **object**, which
survives `words.clear()`. Its elements don't. The checker sees the pointer to an
owner in the representation, and treats it like mapping `words` directly.

[ranges.cpp](../examples/place-sets/ranges.cpp) is the short version. See also
the [libc++ tests](../libcxx/test/libcxx/containers/sequences/vector/lifetime-from-range-lazy.verify.cpp).
What isn't there yet:

* **Projections** are single-`return` unary lambdas with by-reference
  captures of scalars and owners. No by-value `std::string` parameter, no
  member pointers, no capture by copy.
* **One projection per pipeline.** A second `transform` is an error.
* **Passing a pipeline** to another inferred function loses the lambda, so
  reading it there is an error. Creating it inside the function is fine.
* **A view of a vector** depends on its *current* elements. Really a `ref_view`
  can be iterated again after the vector grows. We reject that.
* **The construction is diagnosed**, even if `copies` happens to be empty or
  `b` is never read. Likewise for `vector<string_view>`, its elements are treated
  as one set unless it copied another collection of views.
* **`assign_range`, `append_range`, `ranges::to`** and iterating a pipeline by
  hand with `for` have no contracts.

### Open question: virtual dispatch

[Step 10](place-sets-effects.md#6-from-templates-to-actual-runtime-erasure)
works through these cases, including a compiler experiment with an abstract
region for the derived state. This is a design study, not an implementation
of virtual contract checking.

[Compile-only examples](place-sets-virtual.cpp) preserve the cases below.
`trusted_base::read` is now rejected at the call. Supporting it would require
a bound on every override, not just a verified base body.

**The contract of the virtual slot and that of the base implementation need
not be the same.** An empty `Base::touch()` doesn't settle what an override
may do. Even if an override clears only `Derived::b`, the caller can hold an
`int&` into `b` without knowing `Derived` exists. In `f(Base& base, int& x)`,
using `x` after `base.touch()` needs a separation proof; `f(d, d.b[0])`
cannot supply one.

| Possible bound on `touch()` | Clear `Base::a` | Clear `Derived::b` | Clear an unrelated `*target` |
|---|---|---|---|
| No invalidation | No | No | No |
| Only storage owned by the derived part | No | Yes | No |
| All storage owned by the complete receiver | Yes | Yes | No |
| Also include named external dependencies | As declared | As declared | Only if covered |

`this.derived.owned` is a **syntax sketch**, not implemented. Under that
bound, `keep_base` should pass and `lose_derived` should fail. A qualified
`base.Base::touch()` could use a narrower implementation contract. The
`external_storage` override needs more than ownership: `target` may point
outside the receiver or back into `Base::a`. Which external places must a safe
upcast preserve? What does the derived part mean with multiple inheritance?

- **Carbon:** [slides 49–54](https://chandlerc.blog/slides/2026-ndc-techtown-memory-safety)
  require the base effect to cover every override. [Safety Unit 36](https://docs.google.com/document/d/1iIdFpb_B9K9_uyB61PBvbYN-0OU9L06hiVGs3ESRTLs/edit?tab=t.0)
  proposes forwarding derived external place sets into base parameters, e.g.
  `D(^X, ^Y)` extends `B(^(X, Y))`. This is distinct from naming derived-owned
  storage. [Unit 56, issue 6](https://docs.google.com/document/d/1j1DvXHBo32YJlV1o2Y8HTVkkwPfxDFB9wH7ouOGQ6wM/edit?tab=t.0)
  discusses hidden ownership through `Rc` and `Arc`.
- **Mojo:** structs don't have C++ inheritance. The [two-list example](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/origin-design.md#future-direction-selective-invalidation)
  shows the cost of treating `mut self` as potentially mutating the entire
  receiver, even when the method only appends to one list. The [trait proposal](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/exclusivity-trait-abstraction.md#trait-requirements-and-conformance-checking)
  allows implementations to narrow, not widen, required accesses.
