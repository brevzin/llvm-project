# Expression macros

We're going to implement a new language feature that is similar to Swift
expression macros: a macro is declared in a way that looks like a function or
function template, but the body runs at translation time and returns a token
sequence that is expanded at the invocation site.

For now, macros expand to a single expression. Eventually, we may want macros
that can inject declarations or other syntactic forms too, but this design is
limited to expression macros.

Here is a simple example:

```cpp
__macro id(int x) {
    return ^^{ \(x) };
}

auto a = id!(1);
auto b = id!(2L);
auto c = id!(1 + 2) * 3;
```

The declarations of `a`, `b`, and `c` all have type `int`, and `c` is `9`, not
`7`: interpolation preserves the grouping of the argument expression.

## Declaration

`__macro` is a function specifier. A macro declaration is otherwise an ordinary
function declaration: it can be a template, it can be constrained, it can be
overloaded. The return type is not written; it is always
`std::meta::token_sequence`. The body is a consteval function body.

```cpp
template <class T>
    requires std::is_class_v<T>
__macro trace(T&& value) { ... }
```

Macros invoked by name are only ever found by ordinary unqualified or qualified
lookup, never by argument-dependent lookup. A macro name may only appear as the
callee of a macro invocation (below); using it anywhere else is ill-formed,
including inside a token sequence produced by another macro. Both rules follow
from the invocation syntax: the parser has to find the macro before it parses
the arguments. (Operator macros are the exception on both counts: they have no
name at the use site and are found however operator functions are found; see
[Member macros and operator macros](#member-macros-and-operator-macros).)

A macro cannot be virtual, defaulted or deleted, and a non-static member
macro must have an explicit object parameter (all diagnosed). A macro may
declare a parameter pack (`auto&&... xs`, `Ts&&... xs`): each element binds
one argument expression, and a list interpolation expands it — `\(xs...)`,
with a pattern and a separator as needed (see
[Interpolating a list](#interpolating-a-list)). Each element is its own
interpolation, so every argument is still evaluated exactly once, at its own
position:

```cpp
template <class... Ts>
__macro vec(Ts&&... xs) {                       // vec![a, b, c]
  return ^^{ do -> std::vector<...> { std::vector<...> __v;
             __v.reserve(\(sizeof...(xs)));
             \(^^{ __v.__emplace_back_assume_capacity(\(xs)); }...; ^^{})
             do return __v; } };
}
```

(A pack is always an *expression* pack: a function parameter pack's type
must be dependent, so there is no raw `token_sequence...` pack. A trailing
raw parameter is greedy instead, which covers the "rest of the tokens" use.)
Default arguments are allowed: `id!()` binds the default
argument expression exactly as a call would. `name!()` is an empty argument
list — never a single empty token sequence — so a sole raw parameter needs a
default argument (`token_sequence body = ^^{}`) for an empty invocation to be
viable.

Explicit template arguments go after the `!`: `name!<Args>(...)` (or
`{...}` / `[...]`). This is how a macro takes a *type* — or a template, a
constant, a reflection — as a real template parameter, with all that implies:
constraints, overloading, and a "no viable macro" error at the invocation:

```cpp
template <class E> requires std::is_enum_v<E>
__macro bitmask_type() { ... \(^^E) ... }

enum class Permission : int { Read = 1, Write = 2 };
bitmask_type!<Permission>();

template <class To> __macro as(auto&& e) { ... }   // explicit and deduced
as!<int>(3.9);
```

The `!` comes first so that it alone marks a macro invocation: the parser
knows what it is reading at `name!`, before any `<`. That also means no
`template` keyword is ever needed, even on a dependent object
(`obj.m!<T>()`, where `obj.template m<T>!()` would have been required), and
`!<` cannot mean anything else, since `!` cannot follow a name. As for a
template-id naming a function, only the macro templates of an overload set
are candidates; if there are none, the name "does not name a template but is
followed by template arguments". A dependent template argument defers the
expansion to instantiation, as a type-dependent argument does. An empty
argument list is still written: `bitmask_type!<Permission>();`.

## Invocation

A macro is invoked as `name!(args)` (or `ns::name!(args)`). The `!` is required
and is what distinguishes a macro invocation from a function call. It is
grammatically free: `f!(x)` is not valid C++ today, and `f!=(x)` still lexes as
`!=`.

As in Rust, the argument list may be delimited by any bracket pair:
`name!(args)`, `name!{args}` and `name![args]` are the same invocation, in
every position (expression, member, declaration). The macro's author or user
picks whichever reads best for the shape of the arguments — `vec![1, 2, 3]`,
`define_op!{left_shift, x << y}`. The choice has no semantic effect; a raw
argument simply ends at the closer matching the invocation's opener, with any
other brackets nesting inside it as before. (Nothing is lost: `!` cannot
follow a name in C++, so `f!{` and `f![` are as free as `f!(`.)

The braced form additionally permits a trailing comma — `vec!{1, 2, 3,}` —
exactly as a braced initializer list does and a call does not; pick braces
when the arguments are a *list* (one per line, appended to, diffed). Two
boundary cases follow the obvious rules: a trailing comma requires at least
one argument (`f!{,}` is an error, consistent with `f!{}` being an empty
argument list), and a *greedy* raw parameter still captures the comma as a
token — raw means raw, and `define_enum!{A, B, C,}` may well want it.

The `!` is there for the reader as much as for the parser. It says: the
arguments may be captured rather than evaluated, evaluated in rewritten form,
inspected for their spelling, or (for raw parameters) not parsed as expressions
at all. That's true of `check!(a == b)` just as much as of `λ!(_1 > _2)`.

On seeing `name!(`, the parser looks up `name`, determines the parameter shape
of the macro (which positions are raw, see below), and parses each argument
accordingly. All macros in an overload set must agree on the shape.

## Two kinds of parameters

There is one kind of macro, one call syntax, and two kinds of *parameter*,
distinguished by the declared type.

### Expression parameters

Any parameter whose type is not `token_sequence` is an expression parameter.
The corresponding argument is parsed as an assignment-expression in the
caller's context and fully semantically analyzed there, before the macro body
runs. Overload resolution, template argument deduction, and constraint checking
work exactly as for a function call with the same parameter list: `id!(2L)` is
viable because `2L` converts to `int`.

The declared type is a *contract*. It determines viability and the conversion
sequence applied to the argument; it does not create a parameter object.
Nothing is initialized, copied, or materialized. For `int x` and the argument
`2L`, the bound expression is the converted `(int)2L`. For a reference
parameter, the bound expression is the argument itself (after any derived-to-
base or qualification adjustment) with its original value category; no
temporary is materialized for a prvalue argument. `T&& t` deduces `T` the usual
way, so `T` tells the body the value category, as it would in a function.

The idiom is therefore `auto&&` / `T&&`: it binds anything, applies no
conversion, and leaves the argument exactly as written for inspection. Typed
parameters are for the minority of macros that actually want overloading or
conversion.

Because there is no parameter object, some things a `bool` parameter would
seem to give you it does not: a `bool` parameter only admits *implicit*
conversions, so `check!(opt)` with an `explicit operator bool` would fail
overload resolution. A macro that wants contextual conversion asks for it in
the expansion (`if (!\(cond))`) or in a constraint.

### Raw (`token_sequence`) parameters

A parameter of type `token_sequence` is raw. The corresponding argument is not
parsed as an expression; its tokens are captured as written and the body
receives them as a `token_sequence` value. This is the escape hatch for
anaphoric macros (`λ!(_1 > _2)`, where `_1` must see a name the macro
introduces) and for tiny DSLs (`define_op!(left_shift, x << y)`). It is exactly
as unhygienic as a preprocessor macro, and that is the point.

Delimiting is preprocessor-style: `()`, `[]`, `{}` must nest properly (a
mismatched closer is an error); a top-level comma ends the argument. `<>` is
not balanced (same wart as the preprocessor). The tokens are captured after
preprocessing: object-like and function-like macros in a raw argument have
already been expanded, `#` and `##` mean nothing, and `-E` output round-trips.
A raw parameter in the *last* position is greedy: it consumes everything up to
the closing paren, commas included, like `__VA_ARGS__`. That is what lets
`λ!(std::pair<int, int>{_1, _2})` work without the author thinking about it.

A macro may mix the two kinds. Overloads must agree on which positions are
raw.

#### A pack of raw parameters

`std::meta::token_sequence... args` as the last parameter takes *each*
remaining argument as its own raw token sequence, split at top-level commas
as any argument list is — so a macro taking a list never re-splits a greedy
blob itself, tracking brackets by hand:

```cpp
__macro call(std::meta::token_sequence fn, std::meta::token_sequence... args) {
  ...
  std::vector<named_arg> named{parse_named(args)...};   // one 'name = value' each
  ...
}

call!(f, y = sum(P{1, 2}), x = [i = 2, j = 3] { return i + j; }());
```

This is P1219 (homogeneous variadic function parameters) in its narrowest
form: only in a macro, and only for `token_sequence` itself (not a reference
to it). As P1219 has it, the macro is then a template — written that way, it
is the abbreviated function template `auto... args`, the type deduced as
`token_sequence` from the raw arguments — so in the body `args` is an
ordinary pack: `sizeof...(args)`, `args...[i]` (with a constant index),
`{args...}`, folds. The pack must come last, and an operator macro, whose
operands are expressions, cannot have one. The braced invocation's trailing
comma (`m!{a, b,}`) adds no argument. Outside macros,
`std::meta::token_sequence...` is ill-formed as before.

## Inside the body

Within the macro body, a parameter name does not denote a value of its declared
type. It denotes a `std::meta::info` reflecting the bound expression (for an
expression parameter) or a `token_sequence` (for a raw parameter). The body is
a consteval function body: it can compute, branch, build token sequences, call
metafunctions. It just can't evaluate the arguments, because they aren't values
yet.

Template parameters of a macro template are ordinary template parameters and
are usable in the body as usual (`sizeof(T)`, `^^T`, `std::is_same_v<T, ...>`).
Note that spelling `T` inside `^^{ }` pastes the *token* `T`, which is looked up
at the expansion site and won't be found; write `\(^^T)`.

### Reflections of expressions

The reflection of a bound expression supports:

- `type_of(e)`: `decltype(e)` of the argument as written: the declared type
  for an unparenthesized id-expression or member access, otherwise the
  expression's type adjusted for value category. This is what makes `fwd!`
  work (below); note that `decltype(\(e))` in the expansion sees only an
  opaque expression and so reports `int&` for a named `int&&` parameter.
- `source_text_of(e)`: the spelling of the argument as written at the call
  site, as a `string_view`.
- `source_location_of(e)`: its location.
- `is_binary_operation(e)`: whether the expression is a built-in or overloaded
  binary operator application (including rewritten comparisons).
- `operator_of(e)`: for a binary operation, which operator, as the existing
  `std::meta::operators` enumeration.
- `operands_of(e)`: for a binary operation, the two operand expressions as
  reflections, with implicit conversions stripped so that they are the
  operands as written. Each is itself interpolable.

A function parameter's default argument is available the same way:
`default_argument_of(p)`, for a parameter reflection `p` for which
`has_default_argument(p)` holds, reflects that default argument as an
expression. Interpolated, it is what an omitted argument is, not its tokens:
- its names are bound, and access is checked, where it was written;
- a function template's default argument is instantiated;
- it is evaluated where it is interpolated, each time;
- `std::source_location::current()` in it is the macro's invocation.

This is what lets a named-argument `call!(f, y = 2)` supply `x`'s default for
`void f(int x = 0, int y = 0)`.

This is deliberately one step of navigation, not a full AST visitor. A macro
decomposes the shapes it recognizes and interpolates everything else whole.
Swift Testing's `#expect` works this way on the syntax tree; we get to do it on
the semantically analyzed tree, so `f<a>(b) == c` has already been resolved.

### Class interfaces

A generator that fills in what a class hasn't written (`iterator_interface`
injecting `<=>` from `-`, postfix `++` from prefix) has to see everything the
user did write. Operators are often hidden friends, which `members_of` does
not list, since they aren't members. Two queries close the gap:

- `hidden_friends_of(cls) -> vector<info>`: the functions and function
  templates *first declared* by a friend declaration in `cls`, in declaration
  order. That excludes friend classes, friend member functions of other
  classes, and friend declarations of previously declared functions. A
  hidden friend that is later redeclared at namespace scope is still listed:
  "first declared in `cls`" is the whole rule. There is no access context.
  Friends aren't members, friend declarations aren't affected by access
  specifiers, and a hidden friend is callable by anyone holding a `cls`. Like
  `members_of`, it works while the class is being defined (giving the friends
  declared so far) and instantiates a class template specialization first.
- `interface_of(cls, ctx) -> vector<info>`: the class's functional interface.
  First its member functions and member function templates accessible in
  `ctx` (static members, conversion functions and non-special assignments
  included), excluding constructors, destructors and special member
  functions. Then its hidden friends.

(The name `interface_of` is a compromise. `operations_of` read better but sits
one letter from the existing `operator_of`. `associated_functions_of` would
suggest everything argument-dependent lookup finds.)

`hidden_friends_of` is a member-gather query, natively counted and filled;
`interface_of` is library code over the two. Test:
`hidden-friends-of.pass.cpp`.

### Tokens

A raw parameter is a `token_sequence`, a contiguous range of `token`.
A token literal is a primary expression, so `^^{ a + b }.size()` is 3 and
`^^{ a + b }[1]` is the `+` token. `stringize` gives a token's spelling.
A single token's
lexical category is `token_kind_of(tok) -> token_kind`, where `token_kind` is
`{ identifier, keyword, literal, punctuator, annotation, unknown }`. All
operators and punctuators collapse into `punctuator`; *which* one a token is
comes from `punctuator_of(tok) -> punctuator`, an enumeration of C++'s
punctuators (plus `^^` and the splice brackets) whose names follow
`operators` — every operator with a one-token spelling has the punctuator of
the same name without `op_` (`op_plus_equals` / `punctuator::plus_equals`).
A digraph or alternative token is its primary spelling's punctuator (`<%` is
`left_brace`, `and` is `ampersand_ampersand`), and `symbol_of(punctuator)`
gives the primary spelling. As an `operators` value does, a `punctuator`
value interpolates as its token, which is how a macro produces a lone brace
— `^^{ \(punctuator::left_brace) }` — that a token literal, delimited by
braces, cannot spell. Comparing tokens directly (`tok == ^^{ + }`) also
works, since token sequences compare equal by content, but `==` sees
spelling: `^^{ or } != ^^{ || }`, and there is no literal for a lone brace
to compare against. So match with `punctuator_of`:

```cpp
switch (punctuator_of(tok)) {
case punctuator::left_paren: case punctuator::left_square:
case punctuator::left_brace:
  ++depth; break;
...
}
```

A default-constructed `token` has kind `unknown`. To match a specific
identifier, compare against `id(...)` directly (`tok == id("name")`).
To *read* an identifier's spelling,
`identifier_of(tok) -> string_view` (and `u8identifier_of`) is the token
overload of P2996's accessor, with the same contract: anything other than a
single identifier token is not a constant expression, so classify first.
This is what `λ!` uses to find its `_1`/`_2` placeholders — `stringize` also
spells a single token, but it is the whole-sequence renderer, not an
accessor, and says nothing about what the author expected the token to be.
`operator_of(tok) -> operators` converts a token
spelling a complete operator (`(`, `[`, `new` do not qualify) into the
interpolable `operators` vocabulary. Concatenation and
interpolation of `token_sequence` values already exist. There are no grammar
fragment parameters and no parser-combinator API; if a macro wants to treat
raw tokens as an expression, that is a future `parse_expression(ts)`
conversion, not something either of the motivating examples needs.

### Consuming and joining fragments

`find`, `split`, and their balanced and consuming counterparts use token
identity for a `token` or `token_sequence` needle, and punctuator kind for
a `punctuator` needle. For example:

```cpp
static_assert(^^{ a and b }.find(^^{ && }) == token_sequence::npos);
static_assert(^^{ a and b }.find(punctuator::ampersand_ampersand) == 1);
```

The consuming operations update the sequence only on success. For instance,
inside a macro parsing `requires predicate;`:

```cpp
auto start = ts.front();  // ts is nonempty
if (ts.consume_prefix(^^{ requires })) {
    auto predicate = ts.consume_until(punctuator::semicolon);
    if (!predicate)
        std::consteval_error_at(start, "missing ';' after requires");
    // *predicate excludes the semicolon; ts starts after it.
}
```

`consume_prefix` returns `bool`. `consume_until` skips nested groups like
`balanced_find` and accepts the same `{.angles = true}` option. Neither
consumes an empty pattern. `consume_group(punctuator::left_brace)` takes a
whole leading `{...}` and returns its interior. It also accepts the openers
of `()`, `[]`, and `[: :]`. Both extracting operations return
`optional<token_sequence>`: an empty match succeeds, a missing delimiter
returns `nullopt`. Use `source_location_of(tok)` to inspect a token's
position or `std::consteval_error_at(tok, message)` to report an error there.

Join a range of tokens or token sequences explicitly, using the separator as
the receiver. `^^{}.join(parts)` concatenates the fragments, and
`^^{ f(${^^{ , }.join(parts)}) }` inserts them as comma-separated arguments.
Like `list_builder`, `join` skips empty fragments, so optional pieces don't
leave stray separators.

## Interpolation and evaluation

`\(e)` inside a returned token sequence, where `e` is a reflection of a bound
expression, interpolates that expression as a single primary expression. The
grouping of the argument is preserved (`id!(1 + 2) * 3` is `9`), it is not an
id-expression (so `decltype(\(t))` reports the expression's type and value
category, `int&` for an lvalue `int`), and it keeps the caller's name lookup:
`\(x)` always means the `x` the caller wrote, regardless of what the macro
declares around it.

Token sequences nest, and so do their interpolations, with the rule of
nested backquotes: **an interpolation binds to the innermost literal
enclosing it, and each further backslash reaches one literal further out.**
A generator that emits a macro writes the macro's own interpolations as
usual — they stay tokens until the generated macro runs — and reaches its
own level from inside the inner literal with `\\(...)`:

```cpp
consteval {
  for (info e : enumerators_of(^^LogLevel)) {
    auto name = id(identifier_of(e));
    queue_injection(^^{
      template <class... Args>
      __macro \(name)(this Log& self, string_view raw, Args&&... args) {
        ...
        return ^^{ \(self).do_log(::LogLevel::\\(name), \(raw), \(call_args)); };
      }                                       // ^^ the generator's
    });                                       //    everything else: the macro's
  }
}
```

More backslashes than there are enclosing literals is an error. (Rust's
`quote!` has the opposite default — the outermost active quotation claims
every `#var` — which makes exactly this case, generating a macro, the
awkward one; binding inward keeps the common case escape-free.)

### `$` interpolation

`$` is a second spelling of interpolation, as in Kotlin or the shell:

| `$` | `\` | meaning |
|---|---|---|
| `$x` | `\(x)` | interpolate the name `x` (an identifier only: `$x.f()` interpolates `x`, then the tokens `.f()`) |
| `${e}` | `\(e)` | interpolate an expression |
| `${e1, xs...; sep}` | `\(e1, xs...; sep)` | a list (below) |
| `$$x`, `$${e}` | `\\(x)` | one more `$` per enclosing literal |

`\$x` is the identifier `$x`, not an interpolation.

Both spellings are accepted, and can be mixed in one literal.

`$` is recognized only on tokens written in a literal: an identifier spelled
with leading `$`s (`$` may begin an identifier, by default), or `$` tokens
followed by a name or `{`. It is a rule about tokens, not lexing, so it holds
in a `#define` body too. Tokens that arrive any other way are never examined,
so a macro's raw argument is passed through as written: `λ!($1.x > $2.x)`
hands the body the identifiers `$1` and `$2`. In the body's own literals,
`$` followed by a digit is reserved, a keyword after `$` must be written
`${this}`, and a `$` followed by neither a name nor `{` is an error.

### Interpolating a list

`\(e1, e2, ...; sep)` interpolates a list. Its elements are a list as a
function's arguments are — any element may be a pack expansion — and each is
interpolated as `\(e)` would be, with the separator's tokens between
consecutive elements. Without `; sep` the separator is a `,`, so `\(a...)` is
`\(a...[0]), \(a...[1]), ...` and `f(\(a...))` calls `f` with every element:

```cpp
^^{ f(\(a...)) }                                  // f(a0, a1, a2)
^^{ (\(xs...; ^^{ && })) }                        // (x0 && x1 && x2)
^^{ \(^^{ \(target) += \(xs); }...; ^^{}) }      // statements: no separator
^^{ f(\(^^{ static_cast<\(type_of(a))&&>(\(a)) }...)) }   // a pattern
^^{ sum(\(^^{ 0 }, xs..., ^^{ 1 })) }              // fixed elements and a pack
```

The pattern of a `...` is the element expression it follows, by the ordinary
rules of pack expansion. A pattern bigger than one interpolation is a nested
literal, as in the fourth line: its interpolations of the pack make it the
pattern. The separator is any one interpolable value — a token sequence, a
`punctuator`, a token — and cannot be a pack.

**Everything inside `\( )` is the macro's language; a `...` outside it is
always a token.** That is what keeps the two kinds of `...` apart. `\(name)...`
interpolates `name` and then emits `...` — a pack expansion in the generated
code, `xs...` when `name` names the pack `xs` — even inside a fold in the body
that expands a pack `name` there:

```cpp
((l += ^^{ \(names)... }), ...);    // each name followed by the token '...'
```

The empty pack interpolates nothing, separators included, so a list after a
fixed element carries its comma in the pattern: `f(x \(^^{ , \(rest) }...; ^^{}))`
is `f(x)` or `f(x, r0, r1)`. Without a pack, a list is just a list:
`\(x, y)` is `x, y` (a comma expression needs its own parentheses, as in a
call) and `\(x; sep)` is `x`.

Compared with building the same tokens in a fold — a `list_builder`, or a
`token_sequence` and `+=` — a list interpolation is part of the one literal,
so nothing runs per element while the body is evaluated: for `format!` with
three arguments, the macro's cost per call fell from 2.64M to 1.78M
instructions (from 65% over `std::format` to 11%; `std::format` is 1.60M),
and with a new argument type list per call from 12.6M to 10.4M (from 23% over
to 1% over).

Each interpolated expression is evaluated exactly once, at the point where its
interpolation lands in the expansion. This is the rule that makes `check!`
correct, and it has one consequence: **the interpolated nodes of one argument's
expression tree must be disjoint**. Interpolating `cond` and also
`operands_of(cond)[0]` would evaluate the left operand twice, and is
ill-formed. Un-interpolated ancestors are simply discarded (nothing evaluates
the `==` node once its operands have been pulled out). Interpolating the same
reflection twice in *potentially evaluated* positions is likewise ill-formed;
`decltype(\(t))` alongside `\(t)` is fine.

If a macro wants laziness (`log_if!(cond, expensive())`), that is a future
parameter kind, not a change to this default.

An *expression* argument cannot be interpolated into the body of a lambda
inside the expansion (`^^{ [&] { return \(x); } }` is ill-formed). The
argument's names were bound in the enclosing function and were never
captured; evaluating it from a different function would be unsound. Use a
`do` expression for statements. Raw token arguments have no bindings and can
be pasted anywhere — that is how `λ!` builds its lambda body.

Both this rule and evaluate-once see through nested macro invocations:
forwarding an argument into a nested macro's expansion is still an
evaluation of the outer argument, and still cannot land it inside a lambda.

Other interpolations behave as they already do for token injection:
`token_sequence` values are concatenated in place, reflections of types,
templates, namespaces and declarations materialize as the corresponding
tokens, and constant values become literals. An interpolated type works in
every position a named type would, including as a nested-name-specifier:
`\(CT)::should_continue(r)` qualifies into the reflected class directly, with
no `[: :]` wrapper — in expressions, statements (the declaration/expression
disambiguator understands it), declared types (`\(CT)::Inner x;`,
`typename \(CT)::type`), and qualified declarator-ids
(`int \(CT)::member() { ... }` in a declaration-position expansion). Additionally, a value of type
`std::meta::operators` interpolates as the operator's token, so a decomposed
comparison can be re-applied with `\(operator_of(cond))`. Only operators that
are a single token can be interpolated this way; `()`, `[]`, `new`, `delete`
and friends are rejected during evaluation. Use `str_lit` to
turn a `string_view` (such as `source_text_of(e)`) into a string literal token.

## Expansion

The returned token sequence is parsed at the invocation site and must form
exactly one expression; if it does not, the program is ill-formed and the
diagnostic says so. The expression is then used in place of the invocation, as
a primary expression (so `id!(a) * 3` and `λ!(_1 > _2)(1, 2)` group as
expected). `do` expressions are the vehicle for expansions that need
statements.

Names spelled literally in the token sequence are looked up from the expansion
context. Names local to the macro body are not visible to the expansion; to
carry information from the body into the expansion, interpolate it.

The expansion's tokens are located as *expanded at the invocation* and
*spelled in the macro body* — the same two-level source location a
preprocessor macro's tokens have, and through the same machinery. So a
diagnostic that arises inside an expansion is reported at the invocation
(the range `name!(...)`), followed by a `note: expanded from macro 'name'`
pointing into the body, one note per level for nested macros:

```
trym.cxx:62:19: warning: temporary bound to local reference 'data' will be
    destroyed at the end of the full-expression [-Wdangling]
    auto&& data = try_!(get_data<int>());
                  ^~~~~~~~~~~~~~~~~~~~~~
trym.cxx:52:52: note: expanded from macro 'try_'
            do return \(CT)::extract_continue(fwd!(__r));
                                                   ^~~
```

Tokens that came from the invocation itself — a raw token argument's, an
interpolated argument expression — keep their own locations, so a diagnostic
about an *argument* points at the argument. (The lifetime analysis behind
that warning also looks through interpolated arguments to the expressions
behind them, so `fwd!(x)` never hides `x` from `-Wdangling`.)

Expansions nest: an expansion may invoke macros, including (directly or
indirectly) the macro being expanded. Legitimate recursion (a macro peeling
one argument per level) is fine; the depth of nested expansions is bounded by
`-fmacro-expansion-depth=N` (default 256), and exceeding it is a fatal error
showing the elided expansion stack, as for `-ftemplate-depth`. A failed
invocation recovers as an error expression, so it does not cascade (for
instance into deducing `void` for the enclosing `auto` function).

In a template, an invocation is expanded where it appears whenever it can
be, like any non-dependent construct of the template, and waits for
instantiation only when it must:

- A dependent callee, or an argument whose *type* is dependent, defers it up
  front: the macro can be neither selected nor have its parameters bound
  without the types. The invocation is kept as a `CXXMacroInvocationExpr`
  (callee, arguments, and locations), and overload resolution and expansion
  happen at instantiation, exactly as for a call. This is the case that
  matters most, because `fwd!(x)` lives in generic code.
- An argument that is only *value*-dependent (its type is known: `N * 2` with
  `int N`) does not. The macro is evaluated in the template, its parameters
  holding reflections of the dependent expressions. If the body only moves
  them around — interpolating them, or asking structural questions
  (`source_text_of`, `source_location_of`, `type_of`, `is_binary_operation`,
  `operator_of`, `operands_of`) — the expansion is parsed in the template and
  instantiated with it. If the body asks what such an argument *evaluates*
  to (`constant_of`, `extract`, `is_constant_expression`, anything not on that
  list), the evaluation ends quietly and the invocation is deferred, as if
  the body had called `expand_at_instantiation()` (below).
- A macro can also ask to wait, whatever its arguments:
  `std::meta::expand_at_instantiation()`.

Expanding eagerly is what lets a name introduced by an expansion be used by
later code in the template:

```cpp
template <int N>
int f() {
  let!(x, N * 2);   // expanded in the template: 'x' is a local of the pattern
  return x + 1;
}
```

A deferred expansion is parsed in the instantiated context: the parser is
given a scope for the instantiated function with its parameters and with the
instantiations of the locals visible before the invocation, so unqualified
names in the macro's tokens resolve as they would have at the invocation
site.

## Member macros and operator macros

A macro can be a class member. A non-static member macro must take its object
through an explicit object parameter; there is no implicit-`this` form, because
the expansion is parsed at the call site (where `this` means the *caller's*
`this`, if any) and the only way the macro can refer to the object is as an
expression it was handed:

```cpp
struct counter {
  int n = 0;
  template <class Self>
  __macro bump(this Self&& self, int by) { return ^^{ (\(self).n += \(by)) }; }
  static __macro make(int n) { return ^^{ counter{\(n)} }; }
};
c.bump!(2);   p->bump!(3);   counter::make!(1)
```

`obj.name!(args)` and `obj->name!(args)` look `name` up in the object's class
(so a base class's macro is found through a derived object, and `->` follows
an `operator->` chain first), bind the object expression to the explicit
object parameter, and expand as usual; the object expression is evaluated once
like any other argument. An unqualified `name!(args)` inside a member function
that finds non-static member macros is an implicit member access on `*this`,
as it would be for a function. A static member macro is a namespace-scope
macro with a different scope, invoked as `C::name!(args)`; `obj.make!()` is
rejected rather than given the evaluate-and-discard semantics of
`obj.staticfn()`.

Forwarding the object is `fwd!(\(self))` — the same `fwd!` as everywhere
else, composed with interpolation. This works because two rules line up: the
nested invocation binds not to the caller's object expression itself but to
the opaque value that `\(self)` interpolates, and `type_of` on anything that
is not an id-expression or member access is reference-qualified by value
category (decltype semantics). So an lvalue object yields `counter&`, an
rvalue `counter&&`, exactly what `static_cast<\(^^Self)&&>(\(self))` would
produce (also valid, with `Self` interpolated as a reflection since the
macro's template parameters are not in scope at the expansion site). The two
`type_of` regimes agree by construction: for a named forwarding reference the
declared type already encodes the deduced category; for an interpolated
expression the opaque value preserves the category directly.

### Operators

Any overloadable operator can be a macro, except conversion functions (an
implicit conversion sequence cannot expand a macro), allocation and
deallocation functions and literal operators (their "arguments" are not
operands of an expression), and `co_await` (not yet). Operator macros have
only expression parameters, since operator syntax supplies expressions.

An operator macro participates in overload resolution exactly as an operator
function would — member and non-member candidates, argument-dependent lookup,
built-in candidates, and (for `==` and `<=>`) reversed and rewritten
candidates. There is no tie-breaker between a macro and a function: a class
may provide both, and if they tie the operator is ambiguous. The only
difference is what happens once a macro is selected: the operands are bound to
its parameters unevaluated and the expansion replaces the operator expression.
For a rewritten candidate the rewrite applies to the expansion (`a != b` is
`!(expansion)`), and the requirement that a rewritten `operator==` yield
`bool` is checked on the expansion's type, which is only known then.

There is no `!` at an operator use site, and for the motivating case that is
semantically free. `elems[0]` on a tuple:

```cpp
template <class Self, class I>
__macro operator[](this Self&& self, I&& i) {
  if (!is_constant_expression(i))
    return ^^{ runtime_get(\(self), \(i)) };
  return ^^{ get<\(constant_of(i))>(fwd!(\(self))) };
}
```

If `constant_of(i)` succeeds, `i` is a constant expression and not evaluating
it at run time is unobservable; otherwise the macro interpolates it and it is
evaluated once, like a function argument. Either way the caller cannot tell it
from a function — which is also why this beats constexpr function parameters
for this problem: the value-dependent return type is simply the type of the
expansion, with no new kind of function to invent.

The one operator where the missing `!` hides something is sequencing. `<<`,
`=`, `[]` and `->*` guarantee left-before-right even when overloaded; a macro
evaluates its operands in whatever order it interpolates them. For `&&`, `||`
and `,` that is the point — an `operator&&` macro can be lazy, which no
overloaded `operator&&` can — and for the rest it is on the macro's author.

Calling an operator macro with function-call syntax (`operator+(a, b)`) is an
error, as is naming any macro.

### Explicit failure

A macro can decline to produce an expansion by calling
`std::consteval_error_str` (P2758, `<debugging>`; `[[noreturn]]`, so nothing
needs to follow it) in its body. Everywhere else `consteval_error_str`
follows the paper: the evaluation is
*constexpr-erroneous*. It ends at the call, the message is emitted, and the
program is ill-formed, but the expression is not diagnosed again as
non-constant. A macro body evaluation that reports an error, though, produces
no expansion, so the invocation is an **invalid expression**. During substitution that is a
substitution failure: `requires { v[i]; }` is `false` rather than an error.
In a plain context the invocation reports the macro's message:

```
error: expression macro 'operator[]' reported an error
note: constexpr message: index must be a constant expression
```

This is what lets `ranges::begin`-style ladders be written as literal
if-else: the "ill-formed" rungs are `consteval_error_str` calls, observable
through `requires` exactly as the CPO machinery's constrained overload sets
are. `std::constexpr_warning_str` and `std::constexpr_print_str` work in
macro bodies too (a warning does not suppress the expansion), which gives
macros user-authored warnings under `-Wconstexpr-messages`.

### Reproducing named-parameter semantics: `as_lvalue`

A specification like [range.access.begin] speaks about a *named parameter*
`t` — a named forwarding reference, hence an lvalue no matter how the
argument was passed. A macro's `\(r)` preserves the argument's original
value category instead, so an expansion that writes `\(r).begin()` on an
rvalue argument would select `begin() &&` where the CPO selects `begin() &`.
The primitive that restores the function's semantics is

```cpp
as_lvalue(info) -> info
```

a reflection of the expression viewed as if it had been bound to
`auto&& tmp` and then named: identity for an lvalue, a change of view for an
xvalue, a materialized temporary (living to the end of the enclosing
full-expression) for a prvalue. It preserves the source-expression chain, so
the evaluate-once analysis still counts one evaluation.

With that, [range.access.begin] reads off the page — every rung's validity
is expressible from `R`, so ordinary requires-expressions ask the questions
and the expansion answers them:

```cpp
inline constexpr struct begin_fn {
  template <class Self, class R>
  __macro operator()(this Self, R&& r) {
    if constexpr (std::is_array_v<std::remove_reference_t<R>>) {
      return ^^{ (\(as_lvalue(r)) + 0) };
    } else if constexpr (requires(R&& t) {
                           { auto(t.begin()) } -> std::input_or_output_iterator;
                         }) {
      return ^^{ auto(\(as_lvalue(r)).begin()) };
    } else if constexpr (requires(R&& t) {
                           { impl::adl_begin(t) } -> std::input_or_output_iterator;
                         }) {
      return ^^{ ::rng::impl::adl_begin(\(as_lvalue(r))) };
    } else {
      std::consteval_error_str("no-begin", "no viable begin for this type");
    }
  }
} begin{};
```

`auto(...)` is the spec's decay-copy; the ADL rung is spelled through a
qualified helper (`adl_begin`, next to the `void begin(auto&) = delete`
poison pill) rather than a bare `begin(...)`, because expansion tokens are
looked up at the call site, where a bare `begin` would find the CPO object
itself. The usual hygiene idiom — refer to your own things by qualification
or reflection, not by spelling — is load-bearing here.

### Probing validity

When validity genuinely depends on the exact expansion-site expression — on
names or scopes that cannot be represented from the macro's template
arguments — requires-expressions cannot ask the question. For those cases:

```cpp
test_expression(token_sequence) -> optional<info>
```

speculatively parses the tokens as a single expression at the expansion
site, with all diagnostics suppressed and typo correction disabled. On
failure it returns `nullopt`; on success, a reflection of the
*already-parsed* expression, so the macro can inspect it (`type_of` gives
its decltype) and interpolate it — reusing the parse rather than re-emitting
the tokens, and evaluating the interpolated arguments inside it exactly
once. The evaluate-once analysis sees through the probed expression, so
probing an argument and also interpolating it directly is still diagnosed.

Probing is SFINAE-flavored: template instantiations it triggers are
permanent, and an error outside the probed expression's immediate context is
(deliberately) swallowed rather than diagnosed — validity means "parsed and
type-checked", the same contract as `requires`.

A value the speculative parse records as consteval-only — `^^f`, say, which a
macro parses only to evaluate it (`extract<info>(constant_of(*r))`) — is not
one of the invocation site's run-time expressions, and is not diagnosed as
one.

### Seeing the invocation site: `macro_expansion_context`

A macro conceptually expands where it is invoked, so its body should be able
to ask about that context, not just about its arguments. Swift gives macros a
`MacroExpansionContext` parameter; the reflection spelling of the same idea is
a getter:

```cpp
consteval auto macro_expansion_context() -> info;
```

It reflects the context the expansion lands *in*: the enclosing function for
an invocation in expression position, the class for a member declaration,
otherwise the enclosing namespace. A macro that only makes sense in one of
those checks the kind it got and declines otherwise — which is a better
contract than a narrower query like `current_function()` that has no answer
in two of the three positions.

`try_!` is the motivating case. The C-macro spelling had to inject

```cpp
using RT = try_traits<typename [: return_type_of(std::meta::current_function()) :]>;
```

into the expansion, because textual expansion is the only way a C macro can
observe its caller. As an expression macro, both trait specializations are
just values in the body:

```cpp
template <class T>
__macro try_(T&& e) {
  info where = macro_expansion_context();
  if (!is_function(where))
    std::consteval_error_str("bad-try-context",
                             "try_ must be invoked inside a function");

  info CT = substitute(^^try_traits, {remove_cvref(type_of(e))});
  info RT = substitute(^^try_traits, {return_type_of(where)});

  // \(CT) and \(RT) interpolate as the concrete specializations, usable
  // directly as nested-name-specifiers.
  return ^^{
    do -> decltype(auto) {
      auto&& __r = \(e);
      if (not \(CT)::should_continue(__r)) [[unlikely]] {
        return \(RT)::from_break(
            \(CT)::extract_break(static_cast<decltype(__r)&&>(__r)));
      }
      do return \(CT)::extract_continue(static_cast<decltype(__r)&&>(__r));
    }
  };
}
```

The expansion carries no `using` declarations and no reflection calls — only
spliced concrete types. It also gets hygiene for free: `__r` is the macro's
own local, and `\(e)` is an already-bound expression that cannot see it.

Two properties worth naming, both verified:

- A plain `return` inside a `do`-expression body returns from the *enclosing
  function*, which is exactly the control flow `try_` needs; `do return`
  yields the do-expression's value. This is what replaces the C macro's
  `match`/`case`.
- The context tracks the invocation, not the definition: one macro definition
  invoked from functions returning `void`, `int`, `double`, `Widget`, and a
  member returning `bool` reports each of those in turn; the same definition
  invoked in declaration position at namespace scope, in a class, and in a
  default member initializer reports namespace, class, and class.

Implementation: `EvaluateMacroBody` records the invocation's enclosing
function/class/namespace (walked out of `Sema::CurContext`) in a dedicated
`EvalInfo::MacroExpansionContext`. Metafunctions opt into receiving it with
`Metafunction::wantsMacroExpansionContext` — the existing `ContainingDecl`
channel could not be reused, because it carries the injection target that
`define_aggregate` and `annotate` depend on, and is separately set to the
`VarDecl` being initialized during ordinary constant evaluation.

Evaluating it outside a macro expansion is an error rather than a guess,
since there is no expansion whose context could be described.

### Waiting for instantiation: `expand_at_instantiation`

`std::meta::expand_at_instantiation()` makes the macro being expanded wait
for template instantiation. In a templated context (a function template, a
member of a class template, a generic lambda), the call ends the evaluation;
the invocation becomes a dependent expression, and the macro is evaluated
again for each instantiation, where the call does nothing. Outside templates
it does nothing at all. It is the explicit form of what a value-dependent
argument does implicitly (see Expansion), and the call can sit on one path
of the body only.

Its main use is naming something that exists only per instantiation, the
way `this->x` names a member of a dependent base. (This `id!` takes raw
tokens; it is not the identity macro of the Examples section.)

```cpp
__macro id(std::meta::token_sequence name) {
  std::meta::expand_at_instantiation();
  return name;
}

template <class T>
int f(T t) {
  consteval { declare_v(^^{ t * 10 }); }  // injects 'auto v = ...' per instantiation
  return id!(v) + 1;                     // looked up in the instantiated function
}
```

Like a dependent name, `id!(v)` is an expression: naming a type or template
this way would need a `typename`/`template` equivalent. The evaluation the
call ends is discarded, so it belongs at the top of the body. An operator
macro cannot (yet) wait: there is no deferred form of an operator invocation
to keep, and asking is an error. Outside a macro body, the call is an error.

## Name lookup and hygiene

Expression parameters give most of hygiene for free, in both directions:
because `\(x)` interpolates an already-bound expression, a local the macro
declares in a `do` block cannot capture a name inside the caller's argument.
What remains is that the macro's own free names (`helper`, `std::move`) are
looked up at the expansion site, so the caller can shadow them. The idiom to
avoid that is to interpolate a reflection (`[:^^helper:]`, `\(^^std::move)`)
rather than spell the name. Raw parameters are not hygienic at all, by design.

## Examples

### `id!`

As above. Demonstrates that the declared type is honored (`id!(2L)` is an
`int`) and that grouping is preserved.

### `fwd!`

```cpp
template <class T>
__macro fwd(T&& t) {
    return ^^{ static_cast<\(type_of(t))&&>(\(t)) };
}

void g(int x, int& y, int&& z) {
    decltype(auto) fx = fwd!(x);     // int&&
    decltype(auto) fy = fwd!(y);     // int&
    decltype(auto) fz = fwd!(z);     // int&&  (declared type of z, as FWD)
    decltype(auto) fp = fwd!((z));   // int&   (parenthesized: an lvalue)
}
```

This is exactly the preprocessor `FWD(x)`, `static_cast<decltype(x)&&>(x)`,
and it has to be: forwarding depends on the *declared* type of the argument,
and a named rvalue reference is an lvalue expression. That is why `type_of`
on an expression follows `decltype`, and why `\(^^T)` (deduced from the
expression's value category) would be wrong here: `fwd!(z)` would never
move.

### `check!`

```cpp
template <class T>
    requires requires (T&& t) { static_cast<bool>(static_cast<T&&>(t)); }
__macro check(T&& cond) {
    auto text = str_lit(source_text_of(cond));
    auto loc  = source_location_of(cond);

    if (is_binary_operation(cond) && is_comparison(operator_of(cond))) {
        auto ops = operands_of(cond);
        return ^^{ do {
            auto&& l = \(ops[0]);
            auto&& r = \(ops[1]);
            if (!(fwd!(l) \(operator_of(cond)) fwd!(r)))
                ::test::fail(\(text), \(loc), l, r);
        } };
    }
    return ^^{ do {
        if (!static_cast<bool>(\(cond)))
            ::test::fail(\(text), \(loc));
    } };
}
```

`check!(x == y)` reports `"x == y"` with both values; `check!(a == b && c)`
falls through to the whole-expression form instead of failing to compile, as
it does in Catch2. `fwd!(l)` restores the operand's value category so
`check!(std::move(s) == t)` still moves; macros compose, since an expansion is
parsed like any other code and `fwd!` is just a name in it. This is what Catch2
builds with `Decomposer <= a == b` and a page of operator overloads.

### `λ!`

```cpp
__macro λ(token_sequence body) {
    int arity = 0;
    for (token_sequence tok : tokens_of(body))
        if (auto n = placeholder_index(stringize(tok)))   // "_1".."_9"
            arity = std::max(arity, *n);

    list_builder params(^^{ , });
    for (int i = 1; i <= arity; ++i)
        params += ^^{ auto&& \(id("_", i)) };

    return ^^{ [](\(params)) -> decltype(auto) { return \(body); } };
}

std::ranges::sort(v, λ!(_1 > _2));
```

Pure pasting plus one scan to count placeholders. The raw parameter is what
makes this possible; the body must see the lambda's `_1`, not the caller's.

## Implementation notes

The `macro-experiment` branch (May 2026) established the skeleton: `__macro`
as a function specifier, macros as `FunctionDecl`s found and overloaded like
functions, parameter references in the body rewritten to `info`-typed
expressions, a `ReflectionKind::Expression` wrapping an `Expr*`, and a
Sema-to-Parser bridge for parsing the expansion. It did not execute the body
(it pattern-matched a fixed shape), it spliced argument expressions directly
rather than through an evaluate-once opaque value, and it did not handle
dependent invocations. Those are the pieces this design adds.

Interpolated expressions materialize as unique `OpaqueValueExpr`s (source
expression attached, emitted in place), which is how the once-evaluation rule
is realized in the AST and what makes `decltype(\(t))` report value category.
In an expansion parsed in a template, these are transformed with the
template: the argument may be value-dependent, and even if not, it may name
the template's locals, which each instantiation has its own of.

Raw (`token_sequence`) arguments are consumed by the macro, so they are never
values of the program (they would otherwise be diagnosed as consteval-only
values in a run-time context), whether the macro expands now, later, or again
at instantiation.

## Declaration-position invocation

`name!(args);` (or `ns::name!(args);`, with any nested-name-specifier) may
also appear where a declaration can: at namespace scope and at class scope.
With a dependent qualifier in a class template (`P::m!();`), the macro — and
so how its arguments are parsed — is known only per specialization, where the
invocation is expanded. There the expansion is parsed as a *sequence of
declarations* in place of the invocation — the invocation context decides how
the expansion is parsed, exactly as the expression form's single-expression
rule does. This is what makes `define_op` read the way it means:

```cpp
__macro define_op(std::meta::token_sequence name,
                  std::meta::token_sequence pattern) {
  ...
  return ^^{
    struct \(name) { ... };
  };
}

define_op!(left_shift, x << y);   // at namespace scope; no consteval block,
                                  // no queue_injection wrapping
```

At class scope the members are injected under the access specifier in force
at the invocation; the expansion may contain its own access-specifier labels,
and those do not leak past the invocation. An expansion may itself contain
declaration-position invocations.

In a class template, the invocation is recorded among the members and
expands per specialization, in place, with the semantics of
`consteval { queue_injection(...); }`. The block remains the programmable
form, for loops in particular (`for (auto m : members) queue_injection(gen(m))`);
declaration position is the one-shot sugar.

### Naming members injected per specialization

The pattern of such a class does not have the members its specializations
will receive, and nothing says in advance which names they will be. So a
class template that may receive members per specialization — from a deferred
class-scope macro invocation, a deferred consteval block, or an annotation
with an `inject_members` callback (or of a dependent type, which might have
one) — is treated exactly as one with a dependent base class: a name not
found in it, written `this->x` or `C::x`, is looked up again at
instantiation instead of being diagnosed.

```cpp
template <bool B>
struct C {
  long always;
  maybe!(B, long sometimes);
  long f() { return this->sometimes; }   // found in C<true>; an error in
};                                       // C<false>, if f is instantiated
```

The consequences are the dependent-base ones, and only in such classes: a
misspelled `this->x` is diagnosed at instantiation, not definition; a member
template needs `this->template m<...>`, a type `typename C::T`; and an
unqualified name does not find an injected member (it finds whatever the
enclosing scopes have, as with a dependent base — `sometimes` alone above
would be the global). Class templates with no pending injection, and with
annotations that have no `inject_members`, still diagnose unknown names when
defined.

Ordering still matters. Macro and consteval-block injections happen in place,
so later declarations can use what earlier ones injected; `inject_members`
runs after the written members, so its members can be named in member
function bodies (instantiated later) but not in the written members'
declarations.

A mem-initializer may name such a member too. In a class that may receive
members per specialization, a mem-initializer-id that names nothing — no
member, and no type that could be a base — waits for instantiation, keeping
its place among the others, and initializes the member if the specialization
has received one (and is diagnosed there if it has not):

```cpp
template <class Iface> class Dyn {
  void* data;
  consteval { inject_vtable(^^Iface); }      // VTable const* vtable; vtable_for<T>
  ...
  template <class T> Dyn(T&& t)
    : data(&t), vtable(&this->template vtable_for<std::remove_cvref_t<T>>) {}
};
```

That is what a `const` or reference member, which the body cannot assign,
needs. (A dependent base has no counterpart: its members are not initialized
by mem-initializers.)

### The `;` belongs to the invocation

A macro returns a fragment with no terminator — the same fragment an
expression macro would. When the invocation is a whole declaration or
statement, `name!(args);`, the expansion is parsed *followed by that `;`*, in
its own delimited token stream. So:

```cpp
__macro maybe(bool c, std::meta::token_sequence decl) {
  if (extract<bool>(constant_of(c)))
    return decl;          // no ';' of its own
  return ^^{};            // an empty declaration
}

struct S {
  maybe!(sizeof(int) == 4, int x);   // 'int x' + ';'
};

__macro make_struct(std::meta::token_sequence name) {
  return ^^{ struct \(name) { } };  // the invocation's ';' completes it
}
```

An empty expansion leaves an empty declaration (or, at block scope, a null
statement), which is valid everywhere. A macro that does end its expansion
in `;` leaves an extra one, also valid. Neither is diagnosed as an extra
`;` or an empty body: the `;` came from an invocation, not from the user.

## Statement-position invocation

At block scope, `name!(args);` as a *whole statement* is a statement-macro
invocation: the expansion, followed by the invocation's `;`, is parsed as a
sequence of statements in place. Anything else — `m!(x) + 1;` — is an
expression with a macro invocation in it, as before.

- The arguments are those of an expression macro (run-time expressions bound
  to reflections, or raw tokens), evaluated exactly once across all the
  statements of the expansion.
- Directly in a block, the statements join the block: declarations they
  introduce live to its end. That is what a scope guard needs, and the
  placeholder name `_` lets any number of them share a block:

  ```cpp
  __macro defer(std::meta::token_sequence body) {
    return ^^{ scope_guard _{[&] { \(body) }} };
  }

  void f(std::mutex& m) {
    m.lock();
    defer!{ m.unlock(); };
    ...
  }
  ```

- As a substatement (the body of `if`/`else`, a loop, a label), the
  statements form one compound statement, as if braced — which is what C++
  makes of a substatement anyway. Since the expansion is parsed in its own
  delimited stream, a source `else` cannot attach to an `if` in it, so
  `if (c) a!(x); else b!(y);` is correct whatever `a!` expands to, with no
  `do { ... } while (0)`.
- An expression macro invoked as a whole statement still works: its
  expansion `e`, followed by the `;`, is the expression statement `e;`. One
  case needs a rule: at the start of a statement `do` begins a do-while, but
  an expression macro may expand to a do-expression. An expansion that is a
  do-expression — `do -> T { ... }`, or `do { ... }` whose braces are not
  followed by `while` — is parsed as an expression statement. (Knowing where
  the expansion ends is what makes this decidable.)
- In a template, the same eagerness rule as for expressions applies; a
  deferred statement macro expands per instantiation in place among the
  function's statements, with the locals before it visible.
- An invocation takes no attributes.

## Annotation callbacks: `inject_members`

Class annotations support three callbacks, split by phase:

- `on_template_defined(info tmpl)` — after a class template's definition,
  once, with the template; for namespace-scope injections that must precede
  every specialization (`std::tuple_size` et al.).
- `inject_members(info type) -> token_sequence` — **right before the class
  is completed** (after all written members, before field completion and the
  class checks). The returned tokens are parsed as additional members, which
  participate fully in completion: layout, triviality, implicit members.
- `on_complete(info type)` — after completion, with the complete type;
  for measurement (layout asserts, registration) and external injection.
  It also runs for an **enumeration**: after the last enumerator of its
  definition, or at an opaque-enum-declaration (complete as declared, though
  not enumerable: `enumerators_of` needs the enumerator-list). Each
  declaration runs the annotations written on it, so an opaque declaration
  followed by the definition runs none twice. For a member of a class
  template, it runs per specialization — for a scoped member enumeration,
  when its definition is instantiated.

A unary `queue_injection` in `on_template_defined` or `on_complete` injects
into the **nearest namespace enclosing the type** — not into an enclosing
class still being defined (for a nested type), a function body (for a local
type), or the type itself. That is where declarations about the type belong,
and where argument-dependent lookup finds them:

```cpp
struct BitmaskType {
  static consteval auto on_complete(std::meta::info ty) -> void {
    using enum std::meta::operators;
    for (auto op : {op_pipe, op_ampersand, op_caret})
      queue_injection(^^{
        constexpr auto operator \(op)(\(ty) lhs, \(ty) rhs) -> \(ty) {
          return \(ty)(std::to_underlying(lhs) \(op) std::to_underlying(rhs));
        }
      });
  }
};

namespace N {
  enum class [[=BitmaskType()]] Permission : int { Read = 1, Write = 2 };
  struct File { enum class [[=BitmaskType()]] Mode { In = 1, Out = 2 }; };
}
static_assert((N::Permission::Read | N::Permission::Write) == N::Permission(3));
// File::Mode's operators are in N too.
```

The `inject_members` contract: callbacks of multiple annotations run once
each, in annotation order, and each is interleaved with the parsing of its
predecessor's tokens, so a later callback's members can name an earlier
one's. Each callback's members start from the class's default access
(`private` for `class`, `public` for `struct`), regardless of the access in
force at the end of the written body; the tokens may contain their own
access-specifier labels. `inject_members` always receives a **non-dependent,
being-completed type**: for a class template it fires per specialization,
right before that specialization's completion — never on the dependent
pattern, whose member types are dependent (and whose member walk sees
nothing), so any decision computed from them would be garbage. A consequence
is that the subject's template parameter names are not spellable in the
returned tokens: deduce (`auto`), or interpolate reflections computed from
the concrete type (`template_arguments_of`); an annotation's *own* template
parameters are substituted into its token literals as usual. Injections
queued from inside the callback drain only after the class completes.

Two rules of thumb: never evaluate completeness-sensitive predicates
(concepts, `sizeof`) on the subject inside `inject_members` — satisfaction
is cached, and asking early poisons the answer ([temp.constr.atomic]);
inject the question or use `on_complete` instead. And the callback that owns
a phase should do that phase's work: mutate in `inject_members`, measure in
`on_complete`.

## Open questions

Five questions shape the design more than any syntactic choice. None is
decided. They are not independent; [How they interact](#how-they-interact)
comes last.

### 1. When does a macro expand?

**Today:** at the invocation when it can be, otherwise at instantiation (see
[Expansion](#expansion)):
- a dependent callee, or an argument of dependent type, defers the invocation
  up front;
- a body that asks for the value of a value-dependent argument ends quietly
  and defers;
- `expand_at_instantiation()` defers explicitly.

Eager expansion is what lets a name introduced by an expansion be used by
later code in the template, and it is much cheaper. Expanding once in the
template beats expanding once per instantiation. For a `fwd!`-like macro,
parse-time expansion measured about 2.5 µs per use, against about 28 µs at
instantiation.

**The problem:** deferral is silent. A macro meant to expand in the template
that defers because of a mistake — a stray value query, an argument that
turned out to be dependent — still produces the right program, only more
slowly, and nothing says so.

**Options:**
- Keep the model, and make deferral visible: a remark naming each deferred
  invocation and why, or an opt-in on the macro (or the invocation) that makes
  deferral an error.
- Always expand at instantiation inside templates. This is simple and
  predictable, but it gives up the speed, and names introduced by an expansion
  are no longer usable by later code in the template.
- Always expand at the invocation, making a value-dependent query an error
  rather than a deferral. Predictable, but it rejects macros that work today,
  and `fwd!`-style macros in generic code need the deferred form.

Related: a general answer for a macro that introduces a name later code in a
template should find, when its expansion must wait. `id!` is the explicit
form today.

### 2. Where are names in a token sequence looked up?

Hygiene is two separate choices (`hygiene.md` §2), and both are open.

**References the macro writes** (`report_failure`, `std::abs`): looked up
where the literal was written, or where the tokens are injected?
- **Today: at the injection site.** Expression parameters already give the
  caller's side for free: `\(x)` is an already-bound expression, so nothing
  the macro declares can capture a name inside the caller's argument. But the
  macro's own free names can be shadowed by the caller. The idiom is to
  interpolate a reflection instead (`\(^^std::move)`). See
  [Name lookup and hygiene](#name-lookup-and-hygiene).
- **Proposed** (`hygiene.md` §7): identifiers remember the scope they were
  written in. Lookup still happens at injection, since that's when the tokens
  are parsed, but it starts from the recorded scope. Names a declaration
  declares belong to the target (declarator-ids, constructor names,
  mem-initializer-ids). Uses of the target's other names are written
  `this->x`, `\(cls)::x` or `id("x")`, which is the rule C++ already applies
  to dependent bases.
- The cost: a token has to carry its scope, and every injected-declaration
  example that relies on finding the target's members unqualified has to say
  so explicitly.

**Declarations the macro introduces** (`__v`, `lhs`, `_1`): private to the
expansion, or visible to the code around it?
- **Today: visible.** A statement macro's helper names leak into the enclosing
  block (and trip `-Wshadow` when nested).
- The hygienic default makes them fresh. Capture (anaphora, a deliberate `it`
  or `_1` that user code is meant to see) then needs an explicit opt-out.

### 3. What does a macro parameter denote in the body?

**Today:** a non-raw parameter names a `std::meta::info` reflecting the
converted argument expression, so `\(x)` pastes that expression. Getting its
value takes `extract<T>(constant_of(x))`, which repeats the type, and
`[: x :]` is rejected because the operand is not a constant expression.

**Options:**
- (A) A `constexpr` value parameter: `__macro maybe(constexpr bool c, ...)`.
  The argument must be a constant expression, and `c` is a `bool` in the body.
- (B) Allow `[: p :]` when `p` names a macro parameter, reading its value when
  the body is evaluated.
- (C) A library helper, `value_of<T>(x)`. No language change, but it still
  repeats `T`.
- (D) `std::meta::typed_info<T>`: the parameter stays a reflection, converts
  implicitly to `info`, and has an explicit `operator T` and a `value()`
  accessor. It is additive, and keeps both the reflection and the value
  available. The costs are overload and `==` ambiguity, deduction yielding
  the wrapper, and a dependency on `<meta>`.
- (E) Invert the default: a parameter is a value, and a reflection parameter is
  marked, e.g. `^^T&& expr`. Nearly every existing expression, member and
  operator macro uses its parameters as reflections, so all of them would need
  the marker. And for an argument that happens to be constant, an unmarked
  `\(x)` would paste the value instead of the expression — a different value
  category and `decltype` — without a diagnostic.

### 4. What is a token sequence?

**Today:** `token` is a builtin scalar. `^^{...}` is a
`std::meta::token_sequence`: a compiler-owned value type.
- The class declares no data members. The compiler gives it its storage, a
  member no program can name (and reflection does not list), and a token
  literal is created with the class type.
- There is no separate type for the compiler's token array that a program or
  `<meta>` can name.
- A token literal therefore requires `<meta>`, as `typeid` requires
  `<typeinfo>`.
- It is an immutable handle to a view of an append-only buffer, so copies are
  O(1).
- `+=` and `+` append in amortized O(1) per token, writing in place when the
  sequence ends its buffer and copying otherwise. No other copy can see the
  difference.
- `subseq` is an O(1) slice.
- It is a contiguous, borrowed range of `const token`, iterated through a
  lazily materialized array.
- Every operation is native.

Two earlier experiments led here:
- **The original builtin immutable handle:** cheap copies, but quadratic memory
  for `+=`, and slow iteration.
- **A `token_view` literal with `std::vector<token>` as the builder:** flat
  memory, but the whole `vector` interface, and an interpreted vector unless
  each operation was made native.

**Measured** (`token-sequence-performance.md`, Stage 7):
- At or below the original model on nearly every stress workload. Splitting
  is 0.62–0.79×, and 0.62× with `subseq`.
- Memory stays linear.
- The 90 tests and examples compile 1.9% faster than in the original model.

**Open:** what token equality means. Today an interpolated declaration becomes
an annotation token compared by identity, so `^^{ \(^^x) } == ^^{ \(^^x) }`
is false.

### 5. What is an expansion, for diagnostics and tools?

**Today:** an expansion is tokens, parsed at the invocation and spliced in.
No AST node records that a statement or expression came from a macro; only
source locations do.

**This determines:**
- where an error inside an expansion points, and how the note stack explains
  it;
- how a debugger steps through macro code;
- whether tools can resugar the expansion back to what the user wrote
  (`hygiene.md` §1).

**Options:** range from better location tracking alone, to a transparent node
recording each invocation's expansion (for statement sequences as well as
expressions), to resugaring as a supported model.

### The injection mechanisms should agree

Several mechanisms inject tokens:
- expression, statement, declaration and mem-initializer macros;
- `queue_injection` from consteval blocks;
- the annotation callbacks (`inject_members`, `on_complete`,
  `on_template_defined`, and the planned `on_definition`).

Whatever 1 and 2 decide should hold for all of them. Today they differ in
places:
- callback injections target the nearest enclosing namespace;
- pending injections behave like dependent bases;
- declarations injected from a consteval block are parsed in an immediate
  context, which is a known bug.

### How they interact

- **2 decides what 1 means.** With lookup from where the literal was written,
  *when* an expansion happens cannot change *which* declaration a name finds,
  so deferral really is only slower. With lookup at the injection site, an
  expansion deferred to instantiation is parsed in the instantiated context.
  There, argument-dependent lookup at the point of instantiation can find
  declarations an expansion in the template would not, so early and late can
  differ in meaning. Settling 2 hygienically is what makes the current answer
  to 1 safe.
- **3 feeds 1.** Value parameters (A, D, E) need constant arguments. A
  value-dependent argument can then never expand in the template, so it
  always defers. The more a design leans on values, the more invocations
  defer silently.
- **4 sets the price of eager expansion,** the performance side of 1. It is
  otherwise independent.
- **5 depends on 2.** Resugaring needs to know which identifiers the user
  wrote and which the macro wrote, which is exactly what scope-carrying
  tokens record.

## Smaller future work

- Statement position for member (`obj.m!(...);`) invocations; a member
  invocation as a whole statement is an expression statement today.
  (Qualified invocations, `ns::m!(...);`, work in every position.)
- A lazy parameter kind for `log_if!`-style macros.
- `parse_expression(ts)` to turn raw tokens into a bound expression on demand.
- Richer expression reflection: value category queries, unary operators,
  calls, member access, so `check!` can capture intermediates the way Swift
  Testing does.
- Reflection on the pre-conversion argument for typed parameters (`id!(2L)`
  discovering the `2L`).
- A separator form for list interpolation that skips leading/trailing
  separators around an empty pack (`f(x, \(a...))` with no elements).
