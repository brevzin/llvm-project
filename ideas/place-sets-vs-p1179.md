<!-- Copyright Jump Trading LLC -->

# Place sets vs. the Lifetime profile

Three different things are being compared:

1. [P1179R1, *Lifetime safety: Preventing common dangling*](https://github.com/isocpp/CppCoreGuidelines/blob/5baf9fe252d034e8363217efc6e12c2215f2a442/docs/Lifetime.pdf), read as written. Page numbers below refer to the paper. This is not a claim about every implementation or every Profiles paper.
2. The fork's **existing** `-Wlifetime-safety-all` analysis, run on ordinary libc++ code. This isn't an implementation of P1179R1's exact rules.
3. The **experimental** `[[clang::lifetime_checked]]` checker with explicit contracts. Step 1 built a small model of `vector<int>` into Clang; Step 2 uses trusted contracts in libc++ instead. The same corpus runs in both.

The place-set idea itself is not the contribution. P1179 already has possible targets, generations of owned storage, joins, kills, function pre/postconditions and annotations for iterator pairs. The interesting differences are the obligations on definitions, the information preserved at joins, and what happens when proof fails.

## A missed lifetime error in the paper's loop rule

```cpp
int delayed_escape(unsigned n) {
    int x = 1;
    int *p = &x, *q = &x, *r = &x;
    {
        int y = 2;
        while (n--) {
            p = q;
            q = r;
            r = &y;
        }
    }
    return *p;
}
```

No library, callbacks, conversions, raw pointer arithmetic or questionable call contracts. All three pointers are live during every assignment. The dereference dangles for `n >= 3`.

P1179R1 §2.4.9 (pp. 23–25) says to process the loop twice. Its rationale claims all later iterations give the same answer. Apply the paper's copy rule (p. 15) and union joins, writing `xy` for `{x,y}`:

| Header after merging this many back edges | `p` | `q` | `r` |
|---|---|---|---|
| 0 | x | x | x |
| 1 | x | x | xy |
| 2 | x | xy | xy |
| 3 | xy | xy | xy |
| 4 | xy | xy | xy |

Stopping after two passes leaves `y` out of `pset(p)`. `KILL(y)` at scope exit therefore misses `p`. Adding more slots defeats any fixed unroll count. This is a soundness issue, not a preference about diagnostics. It's fixable without changing the annotation system: iterate to a fixed point or reject if convergence cannot be established.

**Both** the existing Clang warning and the new checker catch this. Both accept `delayed_refresh`, which assigns `p = &x` before the scope ends.

## Safe overlap vs. unsafe overlap

```cpp
int before(V& v, int const& x) { int r = x; v.clear(); return r; }
int after (V& v, int const& x) { v.clear(); return x; }
```

For a nonempty local vector, `before(v, v[0])` is safe; `after(v, v[0])` isn't. P1179R1 §2.5, rule `lifetime.3` (pp. 30–31), disallows passing a pointer into a local owner also passed by non-const reference. That's conservative for **both** calls. `lifetime_const` isn't a truthful escape here: both functions really clear the vector.

The prototype checks both definitions under possible aliasing. Both declare `invalidates(v.elements)`. Only `after` needs `disjoint(x, v.elements)`; without it, the **definition** fails. The distinction depends on when the body uses `x`, but callers don't have to know the order. See `before`, `broken`, `after`, and `calls` in the [language test](../clang/test/SemaCXX/lifetime-place-sets.cpp).

## Same possible owners, different relationships

```cpp
auto first = c ? a.begin() : b.begin();
auto last  = c ? b.end()   : a.end();
fill(first, last, 0);          // never a pair

V& r = c ? a : b;
fill(r.begin(), r.end(), 0);   // always a pair
```

The paper **does not** accept the first example just because the sets are equal. Its explicit `lifetime(last,{first})` precondition (pp. 30, 37) requires equal **singleton** sets. But that test also can't accept the second pair when both endpoint sets are `{a.elements,b.elements}`. One could preserve the selection as a separate symbolic identity; that's what the prototype does. See also `returned_sequence`, which passes it through a two-source `find_value` result. Neither same-sequence test proves reachability.

## Independent and const invalidations

P1179R1 §2.5.7.12 (p. 38) explains how to treat non-const operations as non-invalidating, but doesn't model the converse there. A logically const cache refresh can invalidate results. The language test declares `Table::keys` and `Table::values` as separate logical regions. `refresh(this Table const& t)` kills only `t.values`. The checker accepts a subsequent use of the key but rejects a use of the value. This example trusts the primitives. It doesn't prove a hash table implementation upholds its abstraction.

## Measured on the same source file

Run from the checkout with the rebuilt Clang and its libc++:

```sh
build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only \
    -Wlifetime-safety-all ideas/place-sets.cpp
build/bin/clang++ -std=c++26 -stdlib=libc++ -fsyntax-only \
    -DCHECK_PLACES -Wno-dangling-gsl -Xclang -verify=place \
    -Xclang -verify-ignore-unexpected=note ideas/place-sets.cpp
```

The second command verifies diagnostic locations and messages. Remove both `-Xclang` pairs to read them. The macro adds contracts to the same function bodies. These are hand-picked design tests, **not** independent measurements of accuracy.

| Cases in [place-sets.cpp](place-sets.cpp) | Existing warnings | Checked |
|---|---|---|
| `direct`, `alias`, `stale_end`, `stale_copy`, `dangling_temp`, `delayed_escape` | warn | reject |
| `wrapped`, `field`, `overlapping_call`, `reentrant`, `escaped_effect`, `behind_ref`, `hidden_retarget`, `dangling_choice` | miss use | reject |
| `mismatched`, `unknown` | silent | reject by additional requirements |
| `behind_ref_live` | false positive | accept |
| `ordinary`, `sibling`, `allowed_overlap`, `disjoint_call`, `correlated`, `fresh`, `copy_out`, `returned_sequence`, `delayed_refresh` | silent | accept |

Count cases, not warnings: there are two warnings on `dangling_temp` and four annotation suggestions on helpers. `unknown` is a missing proof, not evidence that the callee actually dangles. `mismatched` is a range error. Adding `lifetimebound` to both `choose` references helps the existing warning on `dangling_choice`.

## What this does not establish

P1179 aims for broad coverage of existing code, has output-parameter machinery and models constructs this prototype simply rejects. Our prototype requires annotations, rejects many well-formed programs, and uses call-site body analysis for two examples (`visit`, `retarget`) rather than modular effects. The warning pass is already stronger than the paper's loop rule. The next useful test is to replace those two contextual checks with separately verifiable contracts **without** losing the positive controls.
