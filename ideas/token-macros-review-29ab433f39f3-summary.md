<!-- Copyright 2026 Jump Trading, LLC -->

# Token sequences and macros @ 29ab433f39f3: summary

The short version of `token-macros-review-29ab433f39f3.md`, which has the
probe tables, the library API notes, and the status of every September
finding. Nothing in the compiler or library was changed for this review.
The findings below were compiled at HEAD; the probes are in
`~/tmp/review/p4/` (`cxx.sh file.cpp [-DTn]`), which re-runs September's
corpus (`p3`) plus new ones.

## Where we stand

The surface is broad and mostly works, and about half of September's
findings are fixed (depth limit, `\(^^var)` crash, pack interpolation,
block-scope and class-template declaration macros, `!<>`, `unique_id`). The
breadth has outrun three foundations, and every serious remaining problem
is one of them:

1. **Names.** Macro-written names are looked up and access-checked at the
   expansion site, and macro locals leak. `hygiene.md` §7 has a design;
   none of it is implemented.
   - A namespaced macro must write `::lib::fwd!`; unqualified `fwd!` fails
     at the user's call.
   - `\(^^fn_template)`, `\(^^overload_set)` and `\(^^macro)!` all fail.
     The overload set case interpolates a value of type `info`, which is a
     bug.
   - A member macro can't call its own class's private function.
   - `once!(1); once!(2);` is a redefinition error unless the macro uses
     `unique_id`.
2. **Structure in.** Raw parameters are flat tokens, so every DSL
   hand-parses C++. `traits.hpp` spends about 190 of 866 lines on this,
   including an `is_named` heuristic that lists builtin type keywords.
3. **Structure out.** An expansion isn't a thing: there is no AST node, and
   diagnostics print the expansion. "Evaluated exactly once" is a count of
   interpolations: `sq!(3)` is rejected while `while (!(\(c)))` compiles
   and runs `c` N times.

One hook is missing entirely: nothing fires for a function. `on_definition`
is sketched but not built.

## Other things that are bad

- **Parameter types:** `int n` is an `info` in the body, and reading it
  means `extract<int>(constant_of(n))`. I'd adopt `constexpr` parameters
  (option A), which also makes deferral visible in the signature.
- **Hooks:** `inject_members`, `on_complete` and `on_template_defined` are
  magic member names with different return and target conventions.
- **`declaration_of`:** it grows a `make_*` function per need; a structural
  value with fields would scale better.
- **Deferral:** it is silent, and `expand_at_instantiation()` requests it
  by aborting the evaluation. Deferred expansions still can't see
  init-captures or `template for` variables.
- **Paper drift:** P4380R1's Library API section lacks `find`/`split_at`,
  `unique_id`, `lookup`, `test_expression`, `make_macro` and others.
  `call!` (named arguments) isn't in the paper and should be.

## What is missing, in the order I'd build it

1. Hygiene for macros (with total reflection interpolation as a quick
   interim fix).
2. `on_definition`, plus a declaration-time hook for registration.
3. Pack arguments, `m!(args...)`. Every variadic logging wrapper hits this
   immediately.
4. `parse_type`, `parse_expression` and `parse_parameter_list`, with
   `trait!`'s parser rewritten on them as the acceptance test.
5. `constexpr` parameters and literal values.
6. A by-name parameter kind and interpolation into lambdas (`retry!`,
   `thunk!`, lazy messages).
7. Expression reflection beyond binary operators: call, unary, member,
   subscript.
8. An expansion node, then one-line user errors.

I would not ship another paper revision without the first two.

One cheap idea worth prototyping early: postfix invocation of free macros,
`e.try_!()`. UFCS failed for functions on compatibility grounds, but
`x.name!()` is new syntax, so it breaks nothing and gives P2561-style
chains.

## Next headline

**`match!` plus `enum!`: pattern matching and sum types as a library**, the
sequel to `trait!`. It is the most-wanted feature the committee hasn't
shipped, and it fits the paper's "this subsumes proposal X" argument. A
45-line version already works at HEAD (`~/tmp/review/p4/match.cpp`):

```cpp
return pm::match!(s,
  Circle{r}  => 3.14 * r * r,
  Rect{w, h} => w * h,
  Empty      => 0.0);
// leaving out Rect: "non-exhaustive: missing 'Rect'"
```

Runners-up:

- **Decorators** (`[[=cached]]`, `[[=test]]`, `[[=pre(x > 0)]]`) through
  `on_definition`. This is the better capability investment, since it also
  opens contracts and test registration.
- **A test framework with no `#define`**, which doubles as the acceptance
  test for hygiene.
- **`grad!`**, compile-time symbolic differentiation. It shows off the
  semantically analyzed expression tree, which Rust and Swift macros can't
  see.

## Follow-ups not done

- Promote `match.cpp` into `examples/`.
- Add September's "works today" examples (`comp!`, `matches!`, `dbg!`,
  `aif!`) as tests; none of them made it into the suite.
