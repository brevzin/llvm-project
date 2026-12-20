<!-- Copyright Jump Trading LLC -->

# Place sets: review before implementation

Opus (`claude-opus-latest`), Carbon (`gemini-4-carbon`) and Neon
(`gemini-4-neon`) independently reviewed the same pre-attribute draft and
control cases. This is a synthesis with my assessment, not verbatim output.
[Revised design](place-sets.md) · [C++ control cases](place-sets.cpp)

## Priority 1: check both directions of a contract

**Carbon:** a parameter loan named `x` doesn't syntactically descend from
`v.elements`. A prefix-only kill misses `v.clear(); return x;` when `x` is an
`int const&` into `v`. Seed the entry state with possible dependencies between
parameters, or query that relation on demand. Include indirect ownership.
Unknown means possible overlap unless the interface or ownership proves otherwise.

There's a complementary test for the implementation:

```cpp
[[clang::lifetime_checked(invalidates(a.elements))]]
void wrong(V& a, V& b) { b.clear(); }  // reject this definition
```

`a` and `b` **may** alias. That is enough to kill an iterator into `a` when
checking the body. It is **not** enough to claim the declared effect covers
the operation on `b`. A caller with distinct vectors would miss the kill.
Check effect containment and return provenance for **every** permitted aliasing,
not by testing nonempty intersection. Likewise `from(x)` cannot justify
`return y;` merely because `x` and `y` might alias.

## Priority 2: keep the slot separate from its value

**Neon:** the highest-value reproducer works with two ordinary vectors:

```cpp
auto i = a.begin();
I const& r = i;
i = b.begin();
b.clear();             // change just this line to a.clear() for the control
return *r;
```

On Clang `8ac694f869fa` with `-Wlifetime-safety-all`, `behind_ref` (clear `b`)
gets no warning; `behind_ref_live` (clear `a`) gets an invalidation warning.
Both are backwards. `r` borrows the slot `i`; read its current value on use.
Through a conditional alias, update every possible target conservatively and
forget affected sequence equalities.

**Carbon and Opus:** distinguish three operations on a live slot:

| Operation | Needs valid old loan? | Effect on slot |
|---|---|---|
| Overwrite-only assignment after `clear()` | No | Replace with RHS facts. |
| `++i` | Yes | Preserve origin and sequence, change position. |
| `retarget(i, other)` | Depends on body | Needs a checked writeback effect; reject without one. |

The `fresh` loop already combines these: the argument to `erase` must be live,
the old value becomes stale during the call, and assignment may still replace
it. A user-defined assignment or destructor observing the old value needs a
valid loan. Don't exempt all assignments, even when the syntax looks identical.
`hidden_retarget` tests the danger of ignoring writes through a reference.

## Priority 3: distinguish live results from nearby dead ones

**Carbon:** `same_sequence` must never bypass validity. A fresh result of
`erase` and an old copy can have identical owner paths. Test `fresh` against
`stale_copy` and `stale_end`. The suggested stale examples are already caught
by the invalid bit in the draft. No evidence yet that explicit epoch counters
are required. Never revive earlier loans when issuing a new one.

**Opus:** a result from `inner.elements` must depend on the lifetime of `inner`
itself, including any enclosing owner. One proposed counterexample cleared an
outer vector **only on a throwing path** and returned an element on the other
path. That's not a dangling return: the caller never receives a result on the
throwing path. A conservative summary may reject it. Keep normal and exceptional
effects separate if we want that precision. A real negative test is saving
`inner.front()`, clearing an enclosing vector and returning the saved reference.

**Neon:** for nested owners `disjoint(outer, inner)` must fail for
`inner = outer[0]` even when their addresses are far apart. `disjoint` follows
owned descendants, not arbitrary pointers stored in an object. In particular,
a span doesn't own its elements; name `origin(s)`, not the local span slot.

## Priority 4: preserve relationships across functions

**Neon:** `find_value` returns either endpoint's provenance. Requiring one
syntactic source loses valid calls like `returned_sequence`. Preserve a common
sequence if *every* allowed iterator source must have that sequence. A separate
`same_sequence(result, first)` postcondition can wait until we find an example
that needs it. This doesn't prove that a result is dereferenceable.

**Opus:** storing `first` and `last` in a struct must not bless them as a pair.
Track fields independently and prove the relation at use, or check a declared
class invariant on construction and every possible modification. Mere membership
in the same object is no proof. Keep unsupported storage outside the first subset.

**Neon and Opus:** `visit` needs the effects of its *actual* closure, not just
the call operator's type. Three tests must eventually hold simultaneously:

- `reentrant`: reject clearing the input during iteration.
- `copy_out`: allow appending to an independent destination.
- `escaped_effect`: reject use of an old destination iterator after visiting.

Checking the callback inside the loop addresses the first test but doesn't
export its effects to the caller. An effect projection through the callable is
one option. Until then reject unsupported captures. Don't infer no effects.

## Attribute experiment

All three distinguish a declared **owned interior region** from a computed
**place set**. Opus and Neon suggested an annotated static tag member so
`v.elements` can use C++ member lookup. That's worth comparing with the
class attribute in the revised draft. A static tag has one C++ identity shared
by all instances; the checker must still keep the base `v`, never just the
member declaration. A class attribute avoids introducing a real C++ object.

Carbon stressed ignorability. I tried the class and function attributes with
this compiler: by default it emits `-Wunknown-attributes` and accepts even a
lying wrapper. `-Werror=unknown-attributes` rejects *both* good and bad code.
Neither verifies anything. Require an active checker for checked builds,
distinct trust for audited imports, and reject indirect calls until contracts
survive type erasure. Clang's existing `nonblocking` function-type attribute
is a precedent to examine for that later step.
