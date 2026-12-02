# Token Sequences & Macros: Design Review and Next Steps

Snapshot as of commit `29ab433f39f3`.

## 1. Where We Stand

The system has matured well past "token injection prototype" into a cohesive metaprogramming stack:

* **Value model (`std::meta::token` + `std::meta::token_sequence`)**: `token` is a builtin scalar; `token_sequence` is a compiler-owned, O(1)-copy, amortized-O(1)-append, contiguous borrowed range of `const token` backed by compiler-owned static storage, with native `subseq`, `find`, `balanced_find`, `split_at`, `balanced_split_at`, `+`/`+=`, and `==`.
* **Interpolation**: Both `\(...)` and `$x` / `${...}` work, with inward-binding nesting (`\\(...)` / `$$x`), pack/list interpolation with separators (`\(xs...; sep)`), and direct interpolation of reflected types (including as nested-name-specifiers), templates, namespaces, values, `operators`, `punctuator`, and `declaration_of` descriptions.
* **Macros (`__macro`)**:
  * Expression, statement, declaration (namespace & class scope), member (explicit-object `this Self&&`), operator, and mem-initializer macros.
  * Any bracket delimiter (`()`, `[]`, `{}` with trailing comma), explicit template args (`name!<T>(...)`), qualified calls (`ns::name!(...)`), and homogeneous raw packs (`token_sequence...`).
  * Two parameter kinds: semantically analyzed expression parameters (bound as `info`, evaluate-once, disjoint-operand checked, no lambda-capture smuggling) and raw `token_sequence` parameters (greedy if last).
  * Eager expansion in templates with automatic deferral on dependent types / value queries, plus explicit `expand_at_instantiation()`.
  * `std::consteval_error_str` as SFINAE-friendly macro failure; two-level source locations + `-Wdangling` seeing through macros; `-fmacro-expansion-depth`.
* **Expression reflection & declaration cloning**:
  * `type_of`, `source_text_of`, `source_location_of`, `is_binary_operation`, `operator_of`, `operands_of`, `is_constant_expression`, `as_lvalue`, `test_expression`, `default_argument_of`, `macro_expansion_context`.
  * `declaration_of` + `make_override` / `make_const` / `make_noexcept` / `make_macro` + `template_parameter_list_for`, `template_argument_list_for`, `argument_list_for`, `forwarding_call_for`.
  * `hidden_friends_of`, `interface_of`, `unique_id` / `is_unique_id`, `token_kind_of`, `is_{identifier,keyword,literal,punctuator}`, `punctuator_of`, `symbol_of`, `id`, `str_lit`, `tokenize`, `stringize`.
* **Injection & callbacks**: `queue_injection` (unary & namespace-targeted), `on_template_defined`, `inject_members`, `on_complete` (classes + enums), dependent-base-like lookup for classes with pending injections, and experimental native consteval plugins (`-fconsteval-plugin`).
* **Flagship examples already working**: `trait!` (Rust/Swift-style traits with CPOs, associated types, `as<Trait>`, `dyn`, and precise `check<>`), `each!` (zero-overhead fused range loops), `using_!` (grouped using-declarations), `try_!` (with `do`-expressions and `macro_expansion_context`), `check!` (Catch2-style decomposition), `λ!`, `vec!`, `ranges::begin`, `magic_log!`, `DynRef`, `iterator_interface`, `BitmaskType`, `LoggingVector`, `DeriveDebug`.

---

## 2. What Is Really Good

1. **The `token_sequence` value type + native `balanced_find` / `balanced_split_at`**. Moving away from both the quadratic builtin handle and `std::vector<token>` to a compiler-owned value type with O(1) copy/slice and native balanced splitting is a huge win. `using_!`, `each!`, and `trait!` all read cleanly because of it.
2. **Expression parameters as semantically analyzed, evaluate-once reflections**. This is the single biggest differentiator over both the C preprocessor and Rust's `macro_rules!`. `fwd!`, `check!`, `try_!`, `ranges::begin`, and `operator[]` all work with full C++ type checking, overload resolution, and `-Wdangling` intact.
3. **`declaration_of` + `make_macro` + `forwarding_call_for`**. Solving the "clone a member function signature faithfully (constraints, defaults, qualifiers, templates)" problem semantically instead of forcing users to reconstruct C++ declarator grammar in token loops is the right abstraction boundary.
4. **Inward-binding nested interpolation (`\\(...)` / `$$x`)**. Much better than Rust's `quote!` for macros-that-generate-macros (like `Logger` and `make_macro`).
5. **The `trait!` example**. It stress-tested the whole stack (token parsing, reflection, `consteval_error_str`, `ast-print`, nested template injection, type sugar) and proved that a library can replace concepts + CPOs + type traits + type erasure in one declaration.

---

## 3. What Is Bad / Rough / Unresolved

### A. Hygiene is the #1 elephant in the room
Right now, hygiene is split awkwardly:
* Expression parameters are hygienic (already bound).
* Macro-written references are **unhygienic** (looked up at the injection site), forcing `::std::...`, `::detail::...`, and `\(^^foo)` everywhere — and `\(^^foo)` doesn't even work for overload sets or private helpers.
* Macro-written locals in statement macros leak into the enclosing block (forcing `unique_id` everywhere, as in `each!`, or reserved `__r` names).
* Meanwhile, `ideas/hygiene.md` already has a clean, concrete design ("identifiers carry the scope where they were written; declarator-ids belong to the target; `id()` is the explicit opt-out; access checked per token") that aligns with C++'s existing template rules. Until this is implemented, every non-trivial macro is a minefield of `::` qualification and `unique_id` plumbing.

### B. Macro parameter value semantics (`info` vs. value) is still awkward
Writing `if (extract<bool>(constant_of(c)))` in `__macro maybe(bool c, ...)` is ugly and repeats the type, and `[: c :]` fails. Every non-raw parameter being rewritten to `info` is great for expression macros (`fwd!`, `check!`), but clumsy for declaration/configuration macros that just want a constant value. This is still an open design fork between `(A) constexpr bool c`, `(D) typed_info<T>`, and `(E) value by default, ^^T&& for reflection`.

### C. Two interpolation syntaxes (`\(...)` and `$...`)
Having both `\(e)` and `$x` / `${e}` in the same language is useful for experimenting, but they will eventually need to converge. `$x` is noticeably cleaner in `using_!`, `each!`, and `make_macro` (`$self.impl(...)`), while `\(...)` is noisy. Worth deciding which one is the real P4380 spelling before examples diverge further.

### D. Token equality for interpolated entities is broken
`^^{ \(^^x) } == ^^{ \(^^x) }` is currently `false` because interpolated declarations become annotation tokens compared by identity. That is a surprising footgun for anyone comparing or deduplicating token sequences.

### E. Silent deferral in templates
If a macro is meant to expand eagerly in a template (e.g. to introduce a name or avoid per-instantiation cost) and accidentally triggers a value query on a value-dependent argument, it silently defers to instantiation. Under the current unhygienic lookup rules, early vs. late expansion can even change meaning (ADL at POI).

### F. Inconsistent injection mechanisms
`queue_injection` (from consteval blocks), annotation callbacks (`inject_members`, `on_complete`, `on_template_defined`), and declaration macros all inject tokens, yet have slightly different rules (e.g., consteval-block injections parsed in an immediate context, different target-namespace rules, different dependent-name rules).

### G. `list_builder` vs. list interpolation
`list_builder` is still used in several places (`lam.cxx`, `using-macro.pass.cpp`, `DeriveDebug`) where a runtime-length loop builds a delimited list, while `\(xs...; sep)` handles parameter packs. That is fine, though `list_builder` is bare-bones (e.g. no `empty()`/`size()`, and `operator+=(token_sequence)` silently skips empty sequences, which can surprise users).

---

## 4. What Is Missing

### Language features
1. **`on_definition` annotation callback** (`ideas/on-definition.md`): Rewriting a function body from an annotation (`[[=cached]]`, `[[=trace]]`, `[[=pre!(x > 0)]]`, `[[=post!(r: r > 0)]]`, `[[=retry(3)]]`). This is the biggest missing *capability* — right now you can inject *around* a class, and you can expand *at* a call site, but you cannot wrap/transform an existing function's body.
2. **Hygiene (scope-carrying tokens + expansion-local declarations + macro access/friendship)**: As designed in `ideas/hygiene.md`.
3. **Richer expression reflection**: Currently only `is_binary_operation`, `operator_of`, `operands_of`, `type_of`, `source_text_of`, `source_location_of`, `is_constant_expression`. Missing:
   * Unary operators, function calls (`callee_of`, `arguments_of`), member access (`object_of`, `member_of`), subscripting, conditional `?:`.
   * Value category queries (`is_lvalue`, `is_xvalue`, `is_prvalue`).
   * Without these, `check!(v.size() == 0)` can decompose `==`, but can't decompose `check!(v.empty())` or `check!(f(a, b))` the way Swift Testing's `#expect` does.
4. **Lazy / unevaluated-by-default expression parameters** (or a parameter modifier): For `log_if!(cond, expensive())`, `assert!(cond, msg())`, or short-circuiting `operator&&` without forcing raw `token_sequence` (which loses caller-side semantic analysis and hygiene).
5. **Member macro invocations in statement position**: `obj.m!(...);` is currently only an expression statement, unlike `ns::m!(...);`.
6. **Class-level / member-function-level `on_definition` (invariants)** and **`parse_expression(token_sequence)`** (for turning raw tokens into a bound expression on demand, e.g. inside DSLs).

### Library / API gaps
1. **A query for the current injection target** (the `queue_injection` counterpart to `macro_expansion_context()`), so generators don't have to thread `^^Cls` through every helper.
2. **`token_sequence` ergonomics**: `split_all` / `balanced_split_all` (almost every DSL macro — `using_!`, `trait!`, `each!` — writes the same `for (size_t pos = 0;;)` loop around `balanced_find(punctuator::comma, pos)`), `starts_with` / `ends_with`, `trim` / `strip_parens`.
3. **Diagnostic / resugaring story**: `-Xclang -ast-print` works now, and `report_tokens` exists, but for teaching and debugging, a clean way to inspect macro expansions (like `cargo expand` / `-fmacro-expand-dump`) would be valuable.

---

## 5. Suggested Next Steps (Prioritized)

1. **Implement `on_definition`** (v1 as sketched in `ideas/on-definition.md`, with per-type coordination). Self-contained, directly unlocks `[[=cached]]` out of simulation mode and real `[[=pre!]]`/`[[=post!]]` contracts, and completes the annotation-callback lifecycle (`on_template_defined` → `inject_members` → `on_complete` → `on_definition`).
2. **Resolve macro parameter value semantics** (pick between `(A) constexpr T x` and `(E) value default + ^^T&&`). Leaving it undecided means every new macro and example bakes in `extract<T>(constant_of(x))`.
3. **Prototype scope-carrying hygiene** (`ideas/hygiene.md` §7) on a branch and test it against all existing tests + `trait!` + `each!`. This is the biggest design question EWG will ask about P4380.
4. **Add `balanced_split_all` and fix interpolated-token `operator==`**. Small, high-leverage quality-of-life fixes.
5. **Expand expression reflection** (calls + member access + unary ops) to make `check!` match Swift Testing's `#expect`.

---

## 6. Ideas for the Next Super Catchy Headline Example

Existing flagship examples already cover `trait!`, `each!`, `try_!`, `check!`, `λ!`, `using_!`, and `magic_log!`. Five next-level demos that show off capabilities impossible in C++26 (even with P2996) and work great as Compiler Explorer links:

### 1. Library-level Contracts (`[[=pre!]]` / `[[=post!]]` / `old()`) *(once `on_definition` lands)*
```cpp
[[=pre!(x > 0)]]
[[=post!(r: r > old(x))]]
auto increment(int x) -> int { return x + 1; }
```
P2900 is one of the most contentious features in C++26. Showing pre/postconditions + `old()` + custom violation handlers implemented as a ~150-line library using `on_definition` + `balanced_split_at` + expression macros is an immediate conversation starter.

### 2. Rust-style `match!` / Pattern Matching as a Library *(works today)*
```cpp
auto desc = match!(expr,
    Add(Lit(0), x)  => x,
    Add(x, Lit(0))  => x,
    Neg(Neg(x))     => x,
    Lit(n) if n < 0 => -n,
    _               => 0
);
```
Works *today* with no new language features (`token_sequence` + `balanced_split_at` + `do`-expressions + `std::variant` / reflection of structs). Even a clean subset — `std::variant` alternatives, struct destructuring (`Point{x, y}`), guards (`if ...`), and exhaustiveness checking via `consteval_error_str` — is a killer CE demo.

### 3. Python-style `[[=cached]]` / `[[=retry(3)]]` / `[[=trace]]` Composable Function Decorators *(with `on_definition`)*
```cpp
[[=trace]] [[=cached]]
auto fib(int n) -> long { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
```
Everyone immediately understands Python decorators, and stacking `[[=trace]] [[=cached]]` vs `[[=cached]] [[=trace]]` visually demonstrates why function-body rewriting is a real superpower.

### 4. Compile-time SQL / Regex / Format-String DSL (`sql!` or `re!`) *(works today)*
```cpp
// Typed, zero-overhead, compile-time-checked query returning a generated struct
auto rows = sql!(SELECT name, age FROM users WHERE age > $min_age);
// rows has type vector<Row{string name; int age;}>, checked against Users schema
```
Combines raw `token_sequence` parsing, `$var` expression splicing, reflection over a C++ schema struct, and `define_aggregate` / injected result types.

### 5. Swift Testing's `#expect` (`check!` v2) *(with call/member expression reflection)*
```cpp
check!(users.size() == expected.size() + 1);
// FAILED: users.size() == expected.size() + 1
//   users.size()        => 3
//   expected.size()     => 4
//   expected.size() + 1 => 5
```
Every C++ developer has fought with Catch2/GoogleTest macros; showing full subexpression decomposition with zero preprocessor macros and zero operator-precedence hacks is immediately relatable.

---

**Bottom line:** To build a headline demo *today* with zero compiler changes, **`match!` (pattern matching with exhaustiveness checking)** is the highest-impact choice. For the next compiler feature, **`on_definition` + `[[=pre!]]`/`[[=post!]]`/`[[=cached]]`** is the biggest unlock.
