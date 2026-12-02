# Hygiene: Arguments For and Against Going Beyond the Current Model

Before weighing the two sides, it is worth being precise about what **"what we have now"** actually is — because it is *not* C preprocessor anarchy:

* **Expression parameters are already hygienic.** `\(x)` interpolates an already-analyzed, caller-bound expression, so macro locals can never capture names inside typed arguments.
* **`\(^^entity)` (including overload sets) already gives opt-in definition-site binding and access bypass.**
* **`unique_id()` already gives opt-in gensym** for macro-introduced locals (as used in `each!`).

So the real debate is **opt-in hygiene (what we have now)** vs. **hygiene by default** — specifically across three axes:

1. **Reference lookup**: identifiers in `^^{...}` resolve from the literal's scope instead of the injection site.
2. **Local declaration privacy**: block-scope declarations introduced by macro-written tokens are invisible to user code / surrounding scopes unless opted in (`id()`).
3. **Access checking**: macro-written tokens get the macro's (or injected entity's) access rights, while user-written tokens keep the caller's.

---

## Strongest Arguments IN FAVOR of More Hygienic Injection

### 1. Opt-in hygiene fails silently in practice — even for experts
In the P4380 paper's own carefully written examples, bugs slipped through: unqualified `fwd!(lhs)` in `check!`, `try_!`, and `define_op!`; unqualified `std::get` in `my_tuple::operator[]`.
The failure mode is the worst kind: **it compiles and passes all of the author's tests**, then silently breaks or calls the wrong function in a user's namespace that happens to have a local `std`, `fwd`, or `detail`.

### 2. Eager vs. deferred template expansion is semantically unsound without it
Right now, in a template, an invocation expands eagerly when it can and defers to instantiation when it must. With injection-site lookup, **early and late expansion can have different meanings** (e.g., ADL or newly-visible declarations at the point of instantiation). With definition-site lookup, *when* you expand becomes purely an optimization/observability question, not a semantic difference.

### 3. Encapsulation and private helpers
Today, `Logger::do_log` and `Logger::min_level` must be `public` (or spliced awkwardly via `self.\(^^do_log)`), and `ranges::begin`'s `adl_begin` can't be a private helper of `begin_fn`, because the expansion is access-checked at the call site.
In **C++20 Modules**, this gets worse: an exported macro cannot refer to a non-exported internal helper in its own module purview if lookup happens at the caller's site.

### 4. Ergonomics of writing real macros (`unique_id` and `::` noise)
Look at `each-loop.pass.cpp`: every single local variable in every view's loop has to be declared as `auto s = unique_id("s"), b = unique_id("b"), it = unique_id("it");` and then interpolated as `$s`, `$b`, `$it`. Every library helper has to be spelled `::my::ns::detail::foo` or `\(^^foo)`.
With hygiene by default:
* You just write `auto&& s = $src; for (auto it = ...)` and it's automatically fresh and `-Wshadow`-free.
* You just write `detail::check_fail(...)` and it resolves in your namespace.
* Forgetting an interpolation (`check_fail(text, sloc)` instead of `$text, $sloc`) becomes a **clear phase error** ("`text` is a local of macro `check`; did you mean `$text`?") instead of silently picking up a caller's variable named `text`.

### 5. C++ already chose this model for templates (and EWG will expect it)
Templates beat `#define` precisely because non-dependent names bind at the definition site, not the call site. If `__macro` is pitched to EWG as the modern, safe replacement for `#define`, having macro bodies suffer from call-site name hijacking will be one of the first objections raised.

---

## Strongest Arguments AGAINST More Hygienic Injection (Keeping What We Have)

### 1. Token sequences serve *two* jobs with opposite natural defaults
This is the deepest tension in P4380:
* **Expression/statement macros** behave like opaque functions and want **definition-site lookup**.
* **Code injection into classes/namespaces** (`DynRef`, `iterator_interface`, `trait!`, `LoggingVector`, `DeriveDebug`) behaves like writing code *into the target* and naturally wants **target-site lookup** (`VTable`, `data`, `vtable`, `satisfies_interface`).

Under full hygiene, every class-injection generator written at namespace scope has to thread `cls` around and write `this->data`, `\(cls)::VTable`, `\(cls)::vtable_for<...>`. That is workable (it is the dependent-base rule), **but** it makes the mental model noticeably more complicated: "tokens remember where they were written, *except* declarator-ids, class-head names, constructor names, and mem-initializer-ids, which belong to the target, *except* uses of those same names in the very next line..."

### 2. Massive specification, implementation, and mental-model complexity
"What we have now" can be explained in one sentence: **`token_sequence` is just tokens; they are parsed where they are injected.**
Scope-carrying hygiene requires specifying and implementing:
* Every token carrying `(lexical scope, expansion stamp, user-vs-macro origin)` through `subseq`, `+`, `+=`, `find`, `split_at`, PCH, and consteval plugins.
* What happens with **nested literals** (`^^{ ... ^^{ ... } ... }` in `Logger` / `make_macro`): outer scope, inner scope, or Racket's sets-of-scopes?
* What happens with **macro-body locals vs. `constexpr` locals vs. template parameters vs. `using namespace`** in the generator?
* **Per-token access checking** (and `friend __macro`), which touches a huge surface area of Clang's Sema and is notoriously subtle in C++.
* **Debugging / `stringize` / `-ast-print` opacity**: Today, if you print a `token_sequence` with `stringize` or `-ast-print`, what you see is *literally* what the compiler parses. With invisible scope stamps on tokens, two identically-spelled `lhs` tokens mean different things, and `tokenize(stringize(ts))` silently changes semantics.

### 3. You already solved 80% of the real-world pain with far simpler tools
In C preprocessor macros, hygiene is catastrophic because *every* argument is raw text. Here:
* **Typed expression parameters** already eliminate the #1 hygiene bug (macro locals capturing user argument expressions) *for free*.
* **Overload-set reflection (`\(^^check_fail)`)** already exists in this fork and solves both lookup *and* access for overloaded helpers.
* **`unique_id()`** already solves gensym for the minority of macros that introduce locals in raw-token/statement positions (like `each!`).
* **Compile-time performance**: Every extra piece of metadata on `token` (scope pointer, expansion ID, origin flags) and every custom lookup/access path in Sema has a real compile-time and memory cost.

### 4. It breaks the "just C++ tokens" escape hatch and surprises users in DSLs
In C++, people like knowing that `^^{ ... }` is just syntax. When a user writes a helper function that returns `^^{ return x + 1; }` to be spliced into a class, or writes `trait!` / `each!` / `using_!`, having tokens silently carry invisible lexical scopes from helper functions in `detail` namespaces can produce baffling "why didn't it find `x`?" errors that are much harder to diagnose than a missing `::`.

### 5. Standardization risk (P4380 getting bogged down in CWG for years)
Specifying hygienic macro lookup and access rules for all of C++'s lookup contexts (qualified/unqualified, ADL, `p->A::m`, `p->~T()`, conversion-function-ids, dependent names, templates, modules, friends, nested literals) is a **multi-year CWG wording project** on its own. Keeping `token_sequence` as plain tokens (with `\(^^entity)` + `unique_id()` + expression parameters) is dramatically easier to specify and ship in C++29.

---

## The Takeaway: It Doesn't Have to Be All-or-Nothing

If you look at the three axes separately, they have very different cost/benefit ratios:

* **Axis 1 (Definition-site lookup for all literal identifiers)** is the **highest cost** (touches all of C++ name lookup, clashes with class-injection generators, complicates nested literals and `stringize`).
* **Axis 2 (Expansion-private locals)** is **medium cost, high value** for statement macros, though `unique_id()` already covers the hard cases.
* **Axis 3 (Access)** is mostly already bypassed by `\(^^entity)` (though `Logger`'s `self.\(^^do_log)` is admittedly uglier than `self.do_log`).

The strongest case for **staying close to what we have now** is simplicity, debuggability ("what you `stringize` is what you get"), and shippability — especially since expression parameters + `\(^^overload_set)` + `unique_id()` already cover most of the practical hazards. The strongest case for **going hygienic** is that without it, eager-vs-deferred template expansion is technically unsound, and library authors *will* ship latent `::`-qualification bugs in real macros.
