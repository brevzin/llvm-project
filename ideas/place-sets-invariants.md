<!-- Copyright Jump Trading LLC -->

# From a row of views to a dictionary: review after Steps 34–36

## What does the type promise?

[table.cpp](../examples/place-sets/table.cpp) and
[checked-table.cpp](../examples/place-sets/checked-table.cpp) make different
promises. In the first, the checker tracks the origin of each stored view.
In the second, the class promises that **every live entry borrows this
object's character storage**. A view of a string literal is safe to read but
would violate this particular promise.

| Operation | Plain table with `vector<char>` | Table with the invariant |
|---|---|---|
| Copy slots and characters memberwise | Slots still borrow the original | Reject if the copy retains such a loan |
| Copy characters and rebuild the index | Borrows the copy | Accept |
| Transfer both allocations | Borrows the new owner | Accept for a known local transfer |
| Store a view of an unrelated, live string | Keep its dependency | Reject at a checked boundary |
| Clear the index but keep the text | A copied token survives | Same; a reference to the slot does not |

The important new failure isn't a dangling read. Both objects can be alive
at the copy. Accepting the wrong copy and later summarizing the getter as
`returns_from(this.contents.elements)` would let the caller destroy the **actual**
source without a diagnostic. That is why an invariant needs proof at both
ends of a call.

### What the checker verifies

* A class-level `lifetime_checked(stores(fields.elements, contents.elements))`
  names two direct, single-region owners. The checker resolves the names
  after class completion. The descriptor collection and the scalar storage
  need not appear in that order.
* At a call, check the actual stored loans before using the summary. In the
  definition, seed a symbolic collection of unknown length with the promised
  origin. Constructors start without this assumption for `this`. Check
  user-defined member initializers, and replay the selected defaulted member
  constructors at construction. Reject a bad return object as well as a bad
  local construction.
* Check every normal exit and every checked call that relies on the promise,
  including a call on `this` during a rebuild. A method may briefly break
  the relationship and restore it before either point. This isn't a check
  after every statement, and it doesn't seal public fields. Make them private
  to control who can edit the representation.
* A getter can return a value from the character region without returning
  the slot. A reference to the view adds `slot(this.fields.elements)`.
  The symbolic prefix isn't a write: an observer doesn't publish `clears`
  or `stores`. Only a definite replacement removes the old prefix.

### Limits worth keeping visible

This is a normal-return, checked-code model. It does not prove the invariant
on a caught exception or at arbitrary unchecked reentry. It does not prove
that an index is nonempty or that a token has the right text. Defaulted
assignment is not synthesized; the example verifies a written assignment
operator. Its `assign` call needs independent input, so `t = t` isn't
accepted. The checker does not assume a moved-from collection is empty.

`stores` is doing two jobs. In a function summary it's an effect: a loan may
remain in the destination. On a class it's a restriction on **all** loans at
a boundary. Before generalizing the syntax, distinguish these explicitly.
For example, a future `all_from(fields.elements, contents.elements)` would
be a predicate, not a write. No such new spelling is implemented here.

## Decision for Step 37: start with rehash, not the dictionary

Consider `unordered_map<int, int>` with a live iterator `it` and a reference
`int& x = it->second`. Assume the search succeeded.

| Operation | Old iterator | Old reference |
|---|---|---|
| Rehash | Invalid | Valid |
| Insert, without a proof that rehash is excluded | Possibly invalid | Valid |
| Erase the referenced node | Invalid | Invalid |
| Erase a different node | Valid | Valid |
| Clear | Invalid | Invalid |

The [unordered container requirements](https://eel.is/c++draft/unord.req)
separate traversal from node lifetime. In libc++, `__hash_iterator` in
`libcxx/include/__hash_table` follows `__next_` links; `unordered_map::rehash`
delegates to `__rehash_unique`. A node pointer's address alone doesn't encode
whether an old iterator may still be used. Simply treating the map as its
iterator's parent also fails: the map object survives rehash.

The [compile-only probe](place-sets-rehash.cpp) tries two independently
invalidatable regions using today's contracts. `returns_from(this.nodes, this.order)`
rejects using the old cursor, but also rejects using the old reference because
`returns_from(origin(this))` passes along both possible sources. `returns_from(this.nodes)`
keeps the reference alive, but also admits the stale cursor. These are
failures of the proposed contracts, not measurements on `unordered_map`.

**Update after Step 41:** the third contract in the probe makes traversal
state an independent named dependency rather than another possible origin.
An iterator requires both; `read()` needs both for the operation but lends
only the node. This replaces `anchored` instead of generalizing it.

**Update after Step 49:** `find`, dereference, `rehash` and `clear` now have
these contracts on the [actual map](../examples/place-sets/map.cpp), with
audited hash, equality and
allocator operations. Don't claim precise `erase` until we can distinguish
node identities. `extract` is harder still: an existing reference may stay
valid but cannot be used while the node handle owns the element.

Finally, `unordered_map<string_view, int>` adds a **non-lifetime** obligation.
Changing a backing character can change a stored key's hash or equivalence
without invalidating a single pointer. The standard requires stable answers
from `hash` and `pred` for stored keys. Either prevent such edits through the
dictionary API or model that separately. Calling every character write an
invalidation would lose the mutation/retirement distinction we set out to
preserve.
