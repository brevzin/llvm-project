<!-- Copyright Jump Trading LLC -->

# Step 10: what does a call promise?

Design investigation, not new syntax. Baseline: `4a3c4ba5230d` (Step 9 checker).
[Design so far](place-sets.md) · [Compiler probes](place-sets-effects.cpp) ·
[Finite experiment](place-sets-effects-model.cpp) · [Virtual examples](place-sets-virtual.cpp)

Start with [the two calls](#1-the-experiment-that-decides-what-instantiation-can-buy).
For results see [the model](#4-how-much-information-can-we-afford-to-forget);
for design tradeoffs see [dispatch](#6-from-templates-to-actual-runtime-erasure),
[library cases](#7-stress-the-abstraction-against-c-libraries) and
[the proposed experiment](#implementation-experiment-in-order).

**Recommendation:** experiment with computing a *conditional summary* of a
visible template specialization. Check that summary at each use. Don't try to
classify the specialization itself as lifetime-safe or unsafe. Across a boundary
where the implementation really isn't known, require an upper bound that every
possible implementation satisfies. Use the same representation for both.

Three things I would **not** do:

- Give all mutable arguments exclusive access. That loses the motivating C++
  examples, including perfectly good aliases used before invalidation.
- Interpret `effects_of(expr)` as permission to inline the implementation, or
  `unknown` as permission to call arbitrary unchecked code.
- Add a general-purpose language for describing call sequences to signatures
  before testing how much sequencing we can eliminate from summaries.

## 1. The experiment that decides what instantiation can buy

```cpp
template<class F>
void after(F fn, int& x) { fn(); ++x; }

template<class F>
void before(F fn, int& x) { ++x; fn(); }

using V = std::vector<int>;
auto clearer(V& v) { return [&v] { v.clear(); }; }

V a{1}, b{2};
auto ca = clearer(a), cb = clearer(b);
static_assert(std::is_same_v<decltype(ca), decltype(cb)>);

after(cb, a[0]);  // want OK
after(ca, a[0]);  // must reject
```

Reset the example for `before(ca, a[0])`: we want that call to work. As usual,
assume valid arguments, ordinary integral elements, and no concurrent access.

The first two calls instantiate **the very same function**, down to the same
closure class, overload and capture field. They differ in which object the
field denotes. Returning the lambda from `clearer` is intentional: writing two
separate lambda expressions would give us two types and obscure the problem.
The static assertion is ordinary C++; the checker doesn't yet model returning
this closure. Even without a factory the issue arises with two instances of
one named function object or two values of one function-pointer type.

There are three times at which different facts become available:

| When | What we learn | What we still don't know |
|---|---|---|
| Template definition | `x` is an `int&`; the named `fn` is an lvalue; the use of `x` follows the call | Which `operator()` is selected |
| Instantiation | The actual operations, conversions and cleanups for `F`; here the call clears the vector designated by a capture | Whether that vector owns this particular `x` |
| At a call to `after<F>` | Substitute the closure's captured places and the referent of `x` | Some aliases and dynamic targets may still be unknown |

Consequently **yes** to zero annotations on this template in a checked scope,
*if* we permit a deduced interface for it. **No** to doing that by type
substitution alone. And **no** to accepting all calls merely because the body
can be instantiated. The specializer should produce a reusable obligation,
not a verdict. The caller must either prove it, pass it up in its own contract,
or get an error.

### Derive the interface, don't guess it

Write `X` for the loan bound to `x` at entry, `C` for the specific call on the
local callable, and `K(C)` for the places that call may invalidate. Ignore
copying, cleanup, exceptions and rebinding for the next four lines only:

```text
after:  need valid(X), pre(C), and C preserves X;   may invalidate K(C)
before: need valid(X), pre(C);                      may invalidate K(C)
ca:     K(C) = a.elements
cb:     K(C) = b.elements
```

`after(cb, a[0])` discharges the extra requirement because the local owners are
independent. `after(ca, a[0])` cannot. In `before` the last use of `X` precedes
`C`; nothing requires it to survive. In **both** cases a caller's earlier
iterator into the cleared vector is dead after the call. Accepting `before`
does not entitle the caller to keep using its argument.

This gives a better diagnostic than either “unsafe template” or “borrows
conflict”: point at the call, the use of `x` after `fn()` that created the
obligation, the capture binding, and the `clear` that violates it. For an
explicitly promised interface, diagnose a missing obligation in the definition
instead. Never silently strengthen that interface.

## 2. What Carbon tried and what we should take from it

These are design documents, not a claim about implemented languages.

1. [Safety Unit 14: interface effects](https://docs.google.com/document/d/1vBgR-1hPExxj5QkqTPBRKIHg6WAY1gH-kfJlx1eGX1g/edit?tab=t.0)
   separates what a generic body can assume from what a concrete caller wants
   to know. The proposed delegated effect mentions the operation, not just a
   free-standing effect constant. Why? An effect referring to `self` or an
   argument must be bound to the right *places*. And `swap` changes two slots
   even if the union of their targets doesn't change.
2. [Unit 21: call effect](https://docs.google.com/document/d/1BPx9uG8e2LqpzT-z0SJasimbs39MhOtdhwarcWu2418/edit?tab=t.0)
   considers copying the interface bound, projecting calls, delaying checking
   to instantiation, and checking an explicit bound at instantiation. The
   `GetPtr(); Reset(); use(*p);` example motivates restrictions on a projected
   call. A bare `call(Reset)` can export its effects but doesn't make the
   intervening loan survive. Their `no-move_from` also covers unforming a
   value; our temporal `survives` is narrower.
3. Unit 21's `ReturnFirst` deliberately allows calls in any order, zero or
   more times. One callback uses a pointer, the other frees its allocation.
   Read-then-free may be safe, but the same annotation must also allow
   free-then-read. More syntax for order, intermediate results, overload
   selection and arguments risks rewriting the implementation in its contract.
4. [Unit 25: hybrid permissions](https://docs.google.com/document/d/1snTRAXs8AYGw0TCmKeiZQMR8suhLbpuhWJFbEohOf9Y/edit?tab=t.0)
   and [Carbon #8118, alternatives](https://github.com/carbon-language/carbon-lang/blob/afe180dbe19144f62bf1e66296c147013de15d84/proposals/p008118-memory-safety-intro.md#safety-effects-model-with-flow-sensitive-checking)
   describe the retreat from an effects-first design: too much implementation
   detail, difficult contracts, or poorer definition checking and diagnostics.
   Prefer restricting what a type permits at the boundary, retaining effects
   for events like invalidation. This is not a rejection of effects altogether.

C++ can move overload selection and some verification to instantiation without
inventing a new generic model. But it **cannot** eliminate any of the following:
value-dependent aliasing, separately compiled bodies, type erasure, or the
software evolution problem. If swapping two statements changes which callers
compile, the inferred order was part of the interface whether or not anyone
wrote it down.

### Related precedents, with limits

- Mojo's [access refinement proposal](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/origin-access-refinement.md#forwarding-access-sets-through-generic-wrappers)
  uses `len(value)` to distinguish **projection** of a selected implementation
  from inference. Its alternatives are explicit forwarding and associated
  access sets. The [trait draft](https://github.com/modular/modular/blob/ffb7cffd3c2aa641f9deff6daf26c51d798e2812/Mojo/proposals/exclusivity-trait-abstraction.md#trait-requirements-and-conformance-checking)
  checks inclusion after substitution. Its motivating hidden-origin problem
  is a warning not to interpret an opaque type as having no external places.
  Access conflicts are broader than temporal invalidation.
- Swift's [`rethrows`](https://github.com/swiftlang/swift-book/blob/16a2a4caa408c86fc85bde1e1dfff4745b6e454c/TSPL.docc/ReferenceManual/Declarations.md#rethrowing-functions-and-methods)
  is a useful model for delegating *only* an argument's effect. In contrast,
  `throws(E)` permits throwing another error of type `E`. Similarly, “may
  invoke `fn`” needn't permit the wrapper to do arbitrary other things to the
  same places. Neither formulation alone says which loans remain usable.
- C++ [non-throwing virtual functions](https://eel.is/c++draft/except.spec)
  and [function pointer conversions](https://eel.is/c++draft/conv.fctptr)
  already exhibit the safe direction for weakening a guarantee. But `noexcept`
  is not a proxy for lifetime preservation: `vector<int>::clear()` doesn't
  throw. A function with a `noexcept` specification can invalidate everything
  it owns. A call expression can also include throwing conversions or temporary
  destructors even when the selected function is non-throwing.
- This fork's [function effect analysis](../clang/docs/FunctionEffectAnalysis.rst)
  is a concrete precedent for checking overrides and carrying bounds through
  function types. With `-Wfunction-effects` I tested `[[clang::nonblocking]]`
  callers of `void(*)()` and `void(*)() [[clang::nonblocking]]`: the first
  warned, the second didn't. An unannotated override of a nonblocking base
  method warned when it called an opaque function. These are **warnings**,
  not a verification boundary. See [the implementation](../clang/lib/Sema/SemaFunctionEffects.cpp).
- Rust control, `rustc 1.97.1`, edition 2024: `after(|| a.clear(), &mut b[0])`
  compiles. Using `b` for both arguments fails with E0499 for **both** orders
  below. So does `dispatch(d, &mut d.v[0])` for `dispatch(b: &mut dyn Touch,
  x: &mut i32)`. This is about these signatures, not what Rust can express
  with a different API. The useful C++ target is the safe order *without*
  reorganizing the code to avoid the simultaneous aliases.

```rust
fn before(f: impl FnOnce(), x: &mut i32) { *x += 1; f(); }
fn after(f: impl FnOnce(), x: &mut i32) { f(); *x += 1; }
fn calls() {
    let mut a = vec![1]; let mut b = vec![2];
    after(|| a.clear(), &mut b[0]);  // OK
    before(|| b.clear(), &mut b[0]); // E0499
    after(|| b.clear(), &mut b[0]);  // E0499
}
```

## 3. What the fork actually does

Run [the probes](place-sets-effects.cpp) with the local Clang and libc++:

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only \
    -Xclang -verify -Xclang -verify-ignore-unexpected=note ideas/place-sets-effects.cpp
```

Step 11a moved `target` inside checking. The two calls still instantiate
**one** specialization. Only `after(ca, a[0])` fails, with a note at `++x`.
`baseline` compares the three mechanisms and `slot` simulates a virtual bound
with trusted imports (see §6). Remove both `-Xclang` pairs to see
them. These are compile-only examples; don't run dangling paths.

| Probe | Step 11a result | What it tells us |
|---|---|---|
| `plain_control` | accepts disjoint call | infer the requirement once per specialization |
| `reference_control` | accepts disjoint call | replay can bind an ordinary `int&` as a loan rather than a handle slot |
| `replay_safe` / `replay_unsafe` | accepts disjoint and same-owner before, rejects same-owner after | replay with `int*` already demonstrates the target precision |
| `disjoint`, `alias_not_invalidation`, `overlap` | first two pass, last fails | writing an element and retiring its region differ |
| `hidden_effect` | rejects use in caller | preserving input doesn't imply preserving output |
| `overprotected` | rejects safe call | protection lasts longer than the last use in this body |
| `once_safe` / `twice_unsafe` | accepts / rejects | a callback can be safe only on its first invocation |
| `fictitious_second_call` | rejects safe call | `invokes` has to allow another call |
| `certain_rebind` / `fictitious_zero_calls` | accepts / rejects | `invokes` cannot promise a writeback if zero calls are allowed |
| `rebound_then_expired`, `stateful_repeat` | reject | checking the entry target alone misses a changed slot |
| `ordered` / `reversed` | accepts / rejects | two callbacks, same operations, different safety |
| `indirect`, `erased` | reject | representation/contract missing; neither is evidence of a dangling target |

### Step 11a: what the checker now infers

In a checked scope, a visible void function template with one by-value,
trivial nullary void lambda can delegate invalidations through its reference
captures. The checker appends symbolic capture roots to the specialization's
ordinary inputs. `clearer(a)` and `clearer(b)` supply different bindings for
that same extra input; copying a closure copies the bindings. A factory must
return the lambda directly and capture only reference parameters.

For `after`, the summary kills `capture[0].elements` and requires that `x`
survive that kill. For `before`, the kill is identical but there is no such
requirement. A definite stale use on one symbolic root still fails in the
body. A possible conflict between inputs becomes a requirement at the use,
checked against the actual places at the call or propagated through another
inferred specialization. The caller applies the kills even if there were no
requirements. Inference never retries a failure by replaying the algorithm.
The explicit `contextual` control does replay, now including scalar references.

This is a conservative subset, not the full model below. Kills accumulate
across branches, so mutually exclusive paths and fresh loans through another
input can produce unnecessary requirements. Loops, recursion, captured handle
slots, nontrivial closure lifecycles and inferred writebacks are outside it.
Ordinary and explicitly contracted functions still have to cover their effects.

[`Checker::call`](../clang/lib/Sema/SemaPlaceSets.cpp#L1039) applies an abstract
callback effect inside the algorithm: except for the protected sequence, other
external loans may be dead. [`applyCallback`](../clang/lib/Sema/SemaPlaceSets.cpp#L1187)
checks the actual lambda at the caller, joins the zero-call state and iterates
to a fixed point. It uses `contextual` on the **lambda**, not the algorithm.
A body that calls once still promises only zero-or-more. This explains the
three deliberately safe rejections without calling them compiler bugs.

## 4. How much information can we afford to forget?

[The executable model](place-sets-effects-model.cpp) is independent of Clang.
It has one mutable handle slot `p` and two independent buffers. Both always
have an element. `A` or `B` replaces that buffer's storage, `a` or `b` borrows
its current element into `p`, and `r` reads through `p`. Replacing storage is
not just `clear()` followed by an invalid dereference of an empty container.

```sh
cxx=build/bin/clang++
"$cxx" -std=c++26 -stdlib=libc++ -O2 ideas/place-sets-effects-model.cpp \
    -Wl,-rpath,"$PWD/build/lib/$($cxx -dumpmachine)" -o "$HOME/tmp/effects-model"
"$HOME/tmp/effects-model"
```

Enumerate all `5 + 25 + 125 + 625 = 780` nonempty words of length at most
four. Start `p` at A or B. The caller then does nothing, reads `p`, reads an
old independent loan of A or B, or replaces A or B and reads `p`: six tails.
That's **9,360** cases. A direct interpreter increments generation counters.
The independent summary interpreter stores just:

```text
input p: A | B | stale   →   output p: A | B | stale | invalid execution
plus a two-bit mask of which original buffers' loans may no longer be used
```

A stale *value in a slot* is not an invalid execution. It can still be
replaced. For example, `Aa` and `aA` have identical event bags and kill the
same old loans. Only `Aa` leaves a fresh borrow of A. `rA` is safe on entry A;
`Ar` is not. A fresh `a` after the bad read cannot repair `Ar`.

The 780 bodies produced **42 distinct summary encodings**. At every split of
every word, composing the two summaries produced the summary of the whole.
All 9,360 safety classifications agreed with the generation interpreter.

| Information available to the caller | Accepted | Safe cases lost vs exact |
|---|---:|---:|
| Exact ordered transfer | 4,622 | 0 |
| Require the body to be safe for both live input choices; keep its exact post-state | 4,320 | 302 |
| Exact count of each primitive, any permutation | 2,756 | 1,866 |
| Any finite sequence of the listed primitives, including none | 2,616 | 2,006 |

The permutation row checks **all** permutations, not one arbitrary ordering.
It is the most permissive sound answer given only that bag in this model. The
last row closes the reachable states, not just four unrolls. Neither row
purports to implement Carbon or another existing checker.

Change the abstraction boundary: the whole word is now *one* callback whose
internal order is known. Only its invocation count is abstracted:

| Allowed normal executions | Accepted out of the same 9,360 |
|---|---:|
| Exactly one | 4,622 |
| Zero or one | 4,150 |
| One or more | 4,414 |
| Zero or more | 3,962 |

The model cross-checks positive repetition against one, two and three whole
executions in the generation interpreter. There are only three non-error
boundary states for `p` and the old-loan mask is idempotent. This argument
doesn't generalize to arbitrary loops.

Here `b`, starting at A with the caller `replace A; read p`, needs at least
one call. `rA` starting at A with no further read needs at most one. **Keeping
operations grouped and composing them is more informative than flattening
their effects.** The numbers are not estimates of false positive rates. These
are short straight-line words with fixed buffer identities, no branching,
exceptions, hidden targets or spatial safety. A table over many slots grows
exponentially. It's a small oracle for testing proposed abstractions, not a
proposal to put truth tables in headers.

## 5. A semantic model to test

Use the following as mathematical notation. In particular, the current
attribute parser does **not** parse `effects_of(fn())` or `survives`.

### What is the effect of an expression?

A call is a transition on the checker's state, not just a set of places.
Keep the caller's existing distinction between slots, loans with generations,
selected sequences, owned regions and borrowed external targets. Add formal
names for the callback's environment. Substitute **places**, not source tokens,
for those names at a call. Two formals may substitute to the same place.

```text
summary(input state) → { invalid execution,
                         normal(output state, result dependencies),
                         exceptional(output state) }
```

This is a set of possible outcomes, not three mandatory exits. An infinite
execution must also have no invalid prefix. An input is admitted only if no
allowed execution reaches an invalid operation. Every normal continuation
must work for every normal output, likewise unwinding for exceptional outputs.
A nonreturning call has no normal postcondition to check; it cannot hide a bad
use before it stops. A branch joins alternatives, a sequence feeds the normal
outputs of the first operation into the next, a loop closes the back edge.

This formulation yields a useful direction for approximation: we may **add**
possible kills, **remove** guaranteed writes, widen result origins, require
additional inputs, or reject. We must not turn a possible write into a definite
refresh, drop a hidden place, or turn a common lifetime into sequence identity.
Analyze all legal evaluation orders or reject the expression. A limit on work
is a reason to diagnose inability to verify, not a proof.

### What could a small exported summary look like?

For the restricted case of stable input loans and no renewal, a summary can
consist of `needs` (loans which must be live on entry), `kills` (old loans that
may expire) and conditional non-interference requirements. Example, for two
successive operations `A; B;` which both return normally:

```text
needs = needs(A) ∪ needs(B)
kills = kills(A) ∪ kills(B)
additional obligation = no kill of A can hit a loan required by B
```

This is a sufficient rule for that fragment, not exact for correlated branches.
The asymmetric obligation, not the union, records the observable consequence
of order. `read(x); clear(v);` adds no condition. `clear(v); read(x);` adds
`x` independent of `v.elements`. Neither signature needs to say which line
reads `x`. In both cases the wrapper must export the clear.

For rebinding, the second operation's requirements are interpreted in the
**post-state** of the first. For instance `p = b.data(); clear(a); use(*p);`
requires the new target to survive `clear(a)`, not the original `*p`. The
caller needs `p`'s new origin. For `clear(a); p = a.data();` the same symbolic
origin can instead refer to the *new* generation. Even storing a previously
saved pointer with the same origin is not equivalent. Track the difference
between unchanged, copied from entry, fresh from a surviving owner, and a
join of those alternatives. Returning an iterator also needs a sequence proof.

One practical implementation: keep a small ordered graph **inside** the
checker, then simplify to preconditions and postconditions as above. If the
graph cannot be reduced to the supported interface vocabulary, permit a
visible-body experiment to retain it locally, but refuse an opaque export.
Do not ship the body as a contract by accident.

### What exactly must survive?

```cpp
int* p = a.data();
auto change = [&] { p = b.data(); b.clear(); };
after(change, *p); // imagine a and b are distinct and populated
```

`x` was bound to an `int` in `a` **before** calling `change`. The increment
through `x` is fine. A subsequent `++*p` is not. Saying “`p` survives” is
ambiguous between four claims:

| Claim | In this example |
|---|---|
| The slot holding `p` remains alive | yes |
| The entry loan, i.e. the object originally denoted by `*p`, remains live | yes |
| The slot remains bound to that loan | no |
| Reading through the slot on return is valid | no |

An illustrative spelling for a *declared* version of `after` is:

```cpp
// Sketch only. The unannotated template would deduce the same obligations.
template<class F>
[[effects_of(fn()), survives(x, fn())]]
void after(F fn, int& x) { fn(); ++x; }
```

`effects_of` exports the possible effects to the caller. `survives` is an
input restriction checked by the caller and available to the definition. The
repeated `fn()` names the same operation; it isn't executed twice. `before`
would omit the restriction. This shorthand only describes the restricted
case above; it does not specify a schedule or the lifetime of `fn` itself.

I would use `survives` only for the **entry loan**, named explicitly when a
slot is involved. It prohibits expiration, not mutation, and cannot be
satisfied by creating another object at the same address. A callee may also
*need* live loans unrelated to what survives. `fn` could dereference an
already-dead capture without killing anything. A call with empty `kills` is
not necessarily callable.

In the general model `after` requires the precondition of `C` and validity of
`X` on **all normal exits from C that reach the use**. If a cleanup on the
exceptional path reads `X`, it imposes an additional obligation. If `X` is
used during nested calls, the checker must validate the intermediate uses.
This is different from requiring every argument live throughout the enclosing
function. Start with the stronger no-kill test when more precise reasoning
is unavailable.

### Project a resolved call, not an arbitrary effectful expression

[The design notes](place-sets.md#boundary-modes-and-delegation-primitives) implement the
one-call case as `lifetime_checked(effects_of)`: the expression comes from
the wrapper's body rather than a second spelling in the attribute.

For a first experiment, `effects_of(fn(args...))` should name the contract of
one **selected invocation** with a specific receiver, parameter mapping and
value categories. It neither evaluates the expression nor asserts that a call
is made. The *wrapper* determines count and order. Don't drop the callee's
preconditions. Don't silently include the surrounding call's argument creation
again if the projection refers to parameters already constructed at entry.

```cpp
struct Visitor {
    void operator()() &;   // may clear a
    void operator()() &&;  // may clear b
};

template<class F> void run(F&& fn) { fn(); } // uses the & overload
```

A `decltype(fn)`-only lookup would be wrong. Reuse Sema's selected overload,
ADL, conversions, ref qualification and specialization. A forwarded invocation
may be different. `std::invoke` and customization point objects can introduce
more calls. If we support a source projection, it must be checked against the
selected operation in the body. No second overload-resolution algorithm in
the lifetime checker. Do this **after** ordinary semantic selection; don't let
flow facts change C++ overload resolution, `requires`, mangling or codegen.
An unproved obligation is a diagnostic, not silent fallback to another overload.

There are two separate questions: which implementation can be called, and
which objects can that implementation affect? An exact target does not supply
its environment. An exact environment need not supply a target. `effects_of`
only gives an answer as precise as **both**.

## 6. From templates to actual runtime erasure

| Form at call site | Source of operation bound | How to bind nonlocal places |
|---|---|---|
| Direct checked call | declared summary or a permitted local deduction | actual arguments and receiver |
| `F fn` with a known lambda type | resolved `operator()` summary | closure instance's captures, not `F` alone |
| Function pointer | known target set on every path, or a checked pointer type | arguments; globals/other ambient state need names too |
| Virtual call | contract of the selected virtual slot | complete receiver plus explicitly carried external dependencies |
| Erased `function_ref`-like wrapper | bound checked at construction and every retarget | borrowed callable lifetime **and** the target's environment |
| Owning `std::function`-like wrapper | also bounds for clone, move, destruction and replacement | owning the closure does not confer ownership of its captures |
| Unmodeled foreign or legacy call | none | reject or require a deliberately trusted adapter |

**Substitutability.** For every input allowed by the interface, an implementation
must accept it and produce only permitted outcomes. No stronger preconditions,
no additional possible invalidations, no extra escape, no broader result
sources, no weaker promised refresh, and no loss of promised identity. Check
after substituting the implementation's place mapping. This applies to an
override, converting a function pointer and constructing an erased wrapper.
For example a target requiring `disjoint(a,b)` cannot inhabit a slot callable
with aliases, even if their invalidations are identical. A target that merely
*may* update `out` cannot implement a `rebinds` promise.

A finite target set uses all targets' preconditions, the union of possible
outputs and only common guarantees. Never strengthen this from speculative
optimizer devirtualization. A qualified call or a language-proven unique final
overrider can use the direct implementation contract. An ordinary pointer type
without a bound loses the proof when a known target escapes. A lifetime-tagged
external symbol doesn't fix that. And a type with an effect bound must not be
implicitly forgeable by casting an unchecked pointer.

### The `Base::touch` problem, worked through

```cpp
struct Base { V a; virtual void touch() {} };
struct Derived : Base { V b; void touch() override { b.clear(); } };

void after(Base& b, int& x) { b.touch(); ++x; }
void before(Base& b, int& x) { ++x; b.touch(); }
```

Let `Kslot(b)` be the slot's upper bound, not the effects of the empty body.
In the simple fragment `after` exports `Kslot(b)` **and** needs `X` to survive
that bound. `before` exports the same bound but doesn't need `X` afterwards.
A call to `after(d, d.b[0])` cannot prove the extra condition. If the base slot
promises no invalidation instead, the override itself must fail. It is never
sound to accept both the unconstrained override and the unconstrained client.

**We can already test the caller half.** In `slot` in the [probes](place-sets-effects.cpp)
I gave a trusted final virtual method the bound `destroys(this.extension)` and two
accessors the contracts `returns_from(this.base)` and `returns_from(this.extension)`. Nothing
in this test proves that a real upcast supplies those places. Given that mapping,
the existing checker gets all five judgments:

| Test | Result |
|---|---|
| `insufficient`: export the kill but omit separation | reject `++x` in the definition |
| `visible`: call the repaired `after` with a base element | accept |
| `hidden`: call it with an extension element | reject the call |
| `last_use`: call `before` with that same extension element | accept |
| `not_last`: use that element again in the caller | reject the subsequent use |

So the interesting missing mechanism is not the ability to express
`disjoint(x, b.extension)` for one known region. It is how the virtual slot
gets such a name, who checks its binding, and how a wrapper can forward the
bound without duplicating it.

What if the static type has no name for the affected vector?

- An upper bound of *all dynamically owned regions of the complete receiver*
  handles the first override, but loses uses of `d.a` too. It must follow the
  receiver through upcasts, not enumerate fields of `Base`.
- `this.derived.owned` would preserve `a` in this example. But it depends on the
  exact base subobject path, including repeated and virtual bases. It doesn't
  by itself mean “not reachable through an alias of a base field”. I'd test a
  **named abstract region** on the slot with a checked refinement on each
  implementation before special-casing C++ inheritance layout. For example the
  base exposes `cache`; a derived class maps it to `b.elements`. Every upcast
  must preserve that mapping as a compile-time obligation, even when the client
  only knows an abstract `cache`. Unchecked descendants cannot enter this
  hierarchy through an ordinary unchecked-to-checked conversion.
- Now let `Derived` hold `V* target` and clear `*target`. `target` may point at
  `d.a` or at a completely independent vector. Mapping only owned storage is
  unsound. The base view needs a bound for **borrowed** targets (a place
  parameter or existential environment), maintained through writes to `target`.
  If the target can be rebound during the operation, use the reachable set at
  each access or a bound covering every such binding. A snapshot of `*target`
  at entry is insufficient.

This is where `unknown` needs a precise meaning. [Carbon Unit 40](https://docs.google.com/document/d/1wkOJaUyp19iMywKdbhCRjTvEe7s2RqDLZ2k--81OeMQ/edit?tab=t.0)
includes invalidation of `^any.mutable.owned`, and [Unit 36](https://docs.google.com/document/d/1iIdFpb_B9K9_uyB61PBvbYN-0OU9L06hiVGs3ESRTLs/edit?tab=t.0)
proposes preserving derived external place parameters across upcasts.
[Unit 56 §6](https://docs.google.com/document/d/1j1DvXHBo32YJlV1o2Y8HTVkkwPfxDFB9wH7ouOGQ6wM/edit?tab=t.0)
records unresolved issues involving hidden `Rc`/`Arc` ownership. The C++
prototype's `.any` is a **return-source** wildcard; it does not follow arbitrary
stored pointers. And C++ `const` does not deny writes through a stored pointer
or to a `mutable` field. Neither is a substitute for a closed capability bound.

I would distinguish **bounded unknown** (any behavior inside a verified,
closed set of capabilities, including only the permitted escapes and slot
writes) from **unchecked** (no basis even for assuming the implementation
checks its own uses). Killing all caller loans after an unchecked call does
not prevent dangling accesses inside the call or a hidden escape used later.
Until the environment and override rules exist, reject unresolved dispatch,
including through a `trusted` base. This is a recommendation, **not** a fix in
Step 10. The post-32 review implemented that restriction: the [virtual corpus](place-sets-virtual.cpp) now expects a diagnostic at the open call.

### Why erasing a lambda is a second test of the same design

```cpp
auto clear_a = clearer(a);
std::function<void()> f = clear_a;
auto i = a.begin();
f();
use(*i);
```

The signature has no parameters, yet the call has a target. A different
closure in the same wrapper type can invalidate `b` instead. Even invoking a
`const std::function&` can mutate the target's state. An erased wrapper must
retain a relation between its **value** and the bound on its environment,
not simply a bit on `void()`. A non-owning wrapper additionally requires its
referenced callable to remain live. An owning wrapper additionally runs
lifecycle operations; see libc++'s [clone/destroy/invoke paths](../libcxx/include/__functional/function.h#L141).

A useful first erased type would forbid captures except through a single
explicit environment argument (think function pointer plus checked context
reference). It can demonstrate the rule without pretending that existing
`std::function` carries metadata it doesn't have. Keep unchecked wrappers out
of checked code. If a runtime check is eventually desired, that's a different
cost model, not implicit in these static contracts.

## 7. Stress the abstraction against C++ libraries

A call summary has to account for the *entire operation*, not just the line
spelling `fn()`. The relevant [C++ working draft](https://eel.is/c++draft/)
sections are linked below. Library source links are observations about this
checkout, not requirements on all implementations.

### Argument and result lifetimes

```cpp
struct OnExit {
    V& target;
    void operator()() const noexcept {}
    ~OnExit() { target.clear(); }
};

auto i = v.begin();
after(OnExit{v}, v[0]); // assume v is nonempty
use(*i);                // bad, even though operator() has no effects
```

The increment inside `after` precedes destruction of the parameter. The old
iterator is nevertheless dead by the next statement. A supposed summary that
only projects `fn()` misses the kill. One that accounts for it *before* the
increment wrongly rejects this call. Conversely, a user-defined conversion or
copy constructor can damage an earlier argument before the callee starts.
[C++ parameter destruction](https://eel.is/c++draft/expr.call) may happen at
function exit or at the end of the enclosing full-expression, depending on the
implementation. Model the selected ABI or conservatively cover both. Protect
returned borrows through result materialization and all applicable cleanups.

This suggests two layers: the call expression owns argument evaluation,
parameter construction and caller-side cleanup; the selected operation owns
its body and callee-side cleanup. Give each event exactly one owner. A
call-site projection in a wrapper can't silently stand in for its parameter's
destructor or a discarded callback result's destructor.

### `for_each`: a borrowed input and an escaping output

The non-policy [classic algorithm](https://eel.is/c++draft/alg.foreach) applies
`f` once per element in order and **returns `f`**. The ranges version invokes
`f(proj(*i))` via `invoke` and returns the end and the moved functor. Compare
[libc++ classic](../libcxx/include/__algorithm/for_each.h#L29) and
[ranges](../libcxx/include/__algorithm/ranges_for_each.h#L47). Our small `visit`
returns `void`, takes a copied integer, and analyzes one inline closure. It
is not already a proof of either algorithm.

```cpp
struct Last {
    int* p = nullptr;
    void operator()(int& x) { p = &x; }
};
auto last = std::for_each(v.begin(), v.end(), Last{});
v.clear();
if (last.p) use(*last.p);  // bad on a nonempty input
```

Protecting the range across invocations isn't sufficient. The output contains
a borrow **generated during** an invocation, not necessarily present in the
input `f`. Returning only `returns_from(origin(f))` would be wrong. A first checked
algorithm could forbid retaining the element; a better one would track a
writeback into `f.p`, model the empty range, and transfer dependencies to the
returned object. A projection returning a proxy by value has a different
temporary lifetime. `F&` needn't behave like `F&&`, and ignoring a result
doesn't make destruction disappear.

### `ranges::sort`: two callbacks are not two independent checks

```cpp
// Simplified comparison step, not an implementation of sort.
return comp(proj(x), proj(y));
```

Suppose `proj` fills a scratch buffer and returns a reference into it. The next
projection replaces that buffer. Neither invalidates the **input** range. A
check protecting just the input therefore misses the stale first result passed
to `comp`. The implementation must protect each intermediate through its last
use, under either legal evaluation order. A projection taking a reference to
an ordinary field of a live `x` has a much weaker requirement. This is a test
for a checker, not a claim that an arbitrary stateful projection models
`regular_invocable` or satisfies all of `sort`'s semantic preconditions.

[libc++](../libcxx/include/__algorithm/ranges_sort.h#L45) makes a projected
comparator and passes it to the sorting machinery. Moves, swaps, temporary
pivots, comparisons, iterator operations and their cleanups matter as well.
[Algorithm requirements](https://eel.is/c++draft/algorithms.requirements) allow
copies of function objects unless specified otherwise. Sorting `vector<Owner>`
can invalidate borrows into individual elements' old payloads **without**
invalidating the array of owners. A range-wide no-invalidation bit loses that
distinction. Lifetime checking cannot establish strict weak ordering.

For a first separately checked sorting interface, require callbacks and
selected element operations to preserve the active sequence and all intermediate
loans they can observe. Conservatively invalidate possibly replaced descendants
on exit. Reject unverifiable operations. Don't expose a particular sort's
comparison schedule. If that excludes too much, measure the loss with concrete
comparators before introducing an ordering language.

### `vector<T>::clear`, `emplace_back` and allocator hooks

`clear` is a particularly revealing higher-order algorithm: no callback is
written in its parameter list. [Typed ownership and destruction](place-sets.md#destruction-relocation-moves-and-storage-flow)
accepts only destruction confined to the ownership tree. This is a capability
restriction on an operation, not on the existence of `vector<T>`.

```cpp
struct OnDrop { V* target; ~OnDrop() { target->clear(); } };
// Consider two vectors of OnDrop pointing into different client objects.
```

The type identifies the destructor but not its targets. Its summary needs a
live `target` and may destroy `target->elements`. To project this over a
container we need a summary of **stored external places** as well as the
container's owned places. Insertion, move, swap, field assignment and mutation
through `operator[]` must maintain it. A union is a useful upper bound on
kills, not evidence that any particular pointer was overwritten. A destructor
of one element can invalidate a loan another destructor still needs. Consider
all allowed orders, or constrain the element protocol so they cannot interfere.
This is one reason not to relax the current restriction on `clear` yet.

For `emplace_back`, even a perfect query for `T(args...)` is insufficient:

- [Allocator dispatch](../libcxx/include/__memory/allocator_traits.h#L354)
  selects a custom `construct`/`destroy` when available. A hook has access to
  allocator state and can have external effects even for `T = int`. A prvalue
  expression `T(args...)` isn't identical to constructing in a particular
  slot, followed much later by destruction through the allocator.
- [This libc++ slow path](../libcxx/include/__vector/vector.h#L1142) constructs
  the new element before relocating the old ones. That ordering helps when
  using an argument aliasing an existing element. Reading an old value and
  **retaining** an address into the old buffer are different: `v.emplace_back(&v.front())`
  for a node storing its predecessor can leave a dangling link on reallocation.
  A result from the new generation does not refresh the stored address.
- A throwing constructor, partial move or cleanup has its own exit state.
  Restoring a vector's value says nothing about undoing external effects of
  user code. Don't equate the container's strong exception guarantee with an
  empty exceptional effect.
- Reentering the active owner can violate [library reentrancy rules](https://eel.is/c++draft/reentrancy)
  or representation invariants even without a user-held iterator. A verified
  implementation must keep its own temporary loans safe and either forbid
  conflicting reentry or prove it harmless. A broad post-call kill isn't a
  license to temporarily break invariants across a callback.

I would start with a **local lifecycle** requirement: no hidden external
access, escape or nonlocal writeback for the selected operations, plus explicit
transfer of any stored borrows. Independently model allocation and destruction.
This can be less restrictive than `is_trivially_destructible` for a well-modeled
owner and stricter for a trivially destructible element with a surprising copy
constructor. Add effectful lifecycle operations only after modular stored
borrow summaries exist.

## 8. Comparing the design options

| Approach | Where it shines | What it cannot buy alone |
|---|---|---|
| Fixed explicit upper bound | Separate compilation, virtual slots, ABI and reviewability | Precision for differing targets; unconditional promise for a mutable slot must hold for every target |
| Projection of selected operation | Forwarders and adapters with a *specific* call | Neither an ordering/count guarantee nor a proof of the wrapper's later uses |
| Constraint on effects, e.g. `survives` | States which input a callback may not retire | Doesn't tell the caller what happens to other loans or outputs |
| Restrict capability | Simple generic proofs without enumerating all callbacks | Shallow `const`, hidden references and type erasure can defeat an informal restriction |
| Replay per use (`contextual`) | Precision oracle for visible, small bodies | No standalone guarantee; order leaks into clients, scale/recursion and opacity problems |
| Deduce a residual summary per specialization | Local checked templates; callers supply alias facts | Needs symbolic captures, a bounded summary language, and a policy for interface evolution |

These options compose. The choice is **where to require a fixed bound and
where to permit deduction**, not which single mechanism to use everywhere.

### Candidate defaults

1. Keep Step 3's default for ordinary and separately checked interfaces: no
   exported invalidation or escape beyond the result contract, no assumed
   disjointness. Don't silently add constraints to an already-declared API.
2. In an experimental deduction mode, let a visible, non-exported wrapper in a
   checked scope synthesize the conditions on *delegated* operations. For
   `after`, that includes both the call and survival of `x`. A direct,
   independent `v.clear()` in a supposedly transparent forwarder still needs
   coverage. A visible definition alone is not opt-in: `inline` and `constexpr`
   are not safety policies. Plain source in a dedicated checked experiment can
   test the zero-annotation target without changing legacy code.
3. A declared generic interface may instead explicitly publish a projection
   and constraints. Check the body against them for all admitted input aliases,
   for each selected specialization. Do not let the presence of one benign
   caller make a bad declared interface pass. Classify an unsatisfied inferred
   condition at the use; an unsupported operation or an impossible guarantee
   in the body at the definition/instantiation.
4. Use explicit bounds at open-world boundaries. My initial virtual default
   would be **no invalidation in a checked slot**, not implicit `unknown` and
   not implicit permission to invalidate hidden derived state. That puts the
   burden on slot authors, rather than pessimizing every call. Existing
   unchecked hierarchies remain unchecked. Measure the migration cost before
   making this a language choice.

A counterproposal worth testing: deduce at every definition with no prior
interface declaration, including non-templates. It is uniform, but refactoring
`read_then_clear` into `clear_then_read` silently changes the admissible calls.
An earlier prototype decision was to require that change to be explicit. Test
both policies on the same code before reconsidering it.

### Implementation experiment, in order

**A. Make `after` the acceptance test.** Start with synchronous void calls,
a nonescaping callable with trivial copy/destruction, direct by-reference
captures, scalar/reference inputs and checked vector primitives. Distinguish
a closure *value* from `LambdaExpr` syntax. Track capture fields to their
actual referents, including a factory's result. Represent `fn` by symbolic
capture slots inside a specialization. Extend the replay oracle to `int&` and
zero-argument lambdas; never use replay as a silent fallback for an explicit
contract. Compare diagnostics from symbolic checking to replay.

**B. Expose the smallest useful summary.** Compile straight-line wrappers to
checks on symbolic entry loans, kills, fresh results and slot updates. Compose
those summaries; at joins retain may facts and only common guarantees. Test a
relay of two wrappers to ensure it doesn't need the innermost body. Add choice
and repetition using fixed points. Reject cyclic/oversized analyses until
there is a sound widening. Measure number and size of summaries, time versus
contextual replay, and which diagnostics move from caller to callee.

**C. Test a single erased bound.** Start with a function pointer plus explicit
environment, not arbitrary `std::function`. Check assignment, conditional
selection and forwarding. Test across two TUs and through separately compiled
callbacks. `extern template`, invisible definitions and mixed checked/unchecked
binaries need an exported contract or rejection. Any serialized summary must
have a declaration-stable meaning including place bindings; the `places2_`
ABI experiment isn't a general solution for higher-order values.

**D. Return to virtual slots only with an erasure story.** Reuse the same
conversion checks for overrides. Test both kinds of hidden state, back-aliasing
into the base, qualified calls, final overriders and multiple inheritance.
Do not claim a guarantee for unchecked subclasses. In parallel, keep `clear`
restricted and use the lifecycle examples to determine what stored metadata
we need before widening it.

### Criteria that can disprove the direction

- One `after<F>` specialization, two different captures: accept the independent
  call, reject the overlapping call, accept overlapping `before`, and reject a
  subsequent stale use by that caller. No user-written lifetime clauses on the
  two templates in the deduction experiment.
- Reject `twice` but accept `once` for the same stateful operation. A guaranteed
  rebind must survive one invocation; a possible zero invocations must not
  establish it. Preserve the current `visit`, `copy_out` and `escaped_effect`
  outcomes without replaying the algorithm in the caller.
- A rejected benign callback must be diagnosable in terms of the public
  guarantee. If users need to mirror the exact loop, overload and cleanup
  schedule to explain it, we've rediscovered Unit 21's problem.
- A mismatched erased target must be rejected where it enters the abstraction,
  not merely discovered by inspecting today's callers. If an erased bound
  needs a hidden dependency that we cannot name, don't admit that conversion.
- No conclusion from the model about unrestricted C++. Compare against actual
  programs and adversarial cases, especially exceptions, returned references,
  callbacks retaining an argument and writes through aliases, before expanding
  the guarantee.

The next decision isn't how to spell `effects_of`. It's whether we can make
one template specialization produce useful, reusable **conditional** safety
facts without turning its implementation into its public signature.
