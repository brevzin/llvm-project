# Traits: C++0x concepts, revisited with code generation

Prototype: `examples/traits/` (`traits.hpp` plus `range.cpp`, `shape.cpp`,
`predicate.cpp`, `display.cpp`; build any of them with `./build.sh x.cpp`).
It is a library. It uses reflection, token sequences, `__macro`, and
`consteval` blocks, and needs no new language feature. Writing it found
three compiler bugs, which are fixed (see the end).

```cpp
trait!(Range, {
    typename iterator;
    typename sentinel;
    typename value_type = std::iter_value_t<iterator>;
    requires std::input_or_output_iterator<iterator>;
    requires std::sentinel_for<sentinel, iterator>;

    auto begin() -> iterator;
    auto end() -> sentinel;
    auto empty() -> bool { return self.begin() == self.end(); }
});
```

## The const question

The earlier drafts (concepts-heavy 1/2 and P-concepts-v2) wrote
pseudo-signatures in free-function form, with an explicit self parameter:

```cpp
virtual auto begin(R&) -> iterator = 0;
template <Range R> concept struct Range<R&> : Range<R> { };
```

This makes the trait author fix the receiver's qualification in the
signature. Constness then lives in two places: the trait parameter `R` and
the parameter `R&`. Partial specializations are needed to normalize them,
and an impl has to be written once for `vector<T>` and again for
`vector<T> const`.

**The answer: write pseudo-signatures in member form, and make Self a
cv-qualified object type.**

- **Self** is `T`, `T const`, and so on: never a reference.
  `models<R, Range>` strips the reference, so a forwarding `R&&` just works.
- **A trait function's own qualifiers are added to Self**, the way the
  implicit object parameter works. `auto begin() -> iterator` called on
  Self = `V const` calls `begin` on a `V const&`. `auto area() const` called
  on Self = `V` calls `area` on a `V const&`.
- **Associated types are per-Self.** `Range<V>` and `Range<V const>` are
  separate conformances:

  ```cpp
  static_assert(std::same_as<Range::iterator<V&>,       V::iterator>);
  static_assert(std::same_as<Range::iterator<V const&>, V::const_iterator>);
  ```

  You don't need both `iterator_t<R>` and `iterator_t<R const>`, and
  `const_iterator_t` comes for free.

What follows from this:

- **Most traits never write `const`.** `Range` has none. An unqualified
  function means "whatever Self is".
- **`const` on a trait function is a requirement, not a convenience.**
  `Shape::area() const` means "even a mutable Shape must give its area
  through a const view". A type with only a non-const `area()` does not
  model `Shape` (`NonConstArea` in `shape.cpp`).
- **One impl gives both conformances by ordinary overloading.** This is the
  C++ version of Rust's separate `impl IntoIterator for &Vec<T>` and
  `&mut Vec<T>`. It is spelled the way C++ already spells it:

  ```cpp
  template <class T, std::size_t N>
  struct traits::impl<Range, T[N]> {
      static constexpr auto begin(T (&a)[N]) -> T* { return a; }
      static constexpr auto begin(T const (&a)[N]) -> T const* { return a; }
      // ...
  };
  ```

- **Non-const-iterable views need no special case.** A caching view models
  `Range<V>` and not `Range<V const>`, and `check<>` says why:
  `Range<const caching_view>: no viable 'begin' (needed to deduce 'iterator')`.
- **Defaults are checked under the right constness.** `self` in a default
  body is the trait-view of Self with that function's qualifiers applied.
  In a `const` default, `self` is a view of `S const`, so the body can only
  call what works on const.
- **Value category uses the same rule.** A `&&`-qualified trait function is
  called on `Self&&` (useful for borrowed-range-style `into_view() &&`).
  Rvalue-ness of the argument is never part of Self.

What this does *not* solve is deep-const *coercion* at an API boundary,
from the 2021 post: taking any range and treating it as a `constant_range`.
That is a conversion, not a conformance. In trait terms it is a provided
function (`as_const()`) or an "into" trait like Rust's `IntoIterator`. The
`into_range` post from 2024 is the same idea.

## What one declaration generates

| | |
|-|-|
| `traits::models<T, Range>` | the concept (T may be a reference) |
| `traits::check<Range, T>()` | the same, but failing with *why*: `Range<Grid>: requirement 'std::input_or_output_iterator<iterator>' not satisfied with iterator=int ...` |
| `Range::begin(r)` | a CPO per function: static dispatch, no ADL two-step |
| `Range::iterator<R>` | an alias template per associated type |
| `traits::as<Range>(r)` | `r` seen through the trait: members are exactly the trait's functions, statically dispatched. You can use range-for on it. |
| `Range::dyn` | a type-erased reference, for traits with no associated types (Rust's "object safety"). Calls go through the same dispatch, so impls, members, and overridden defaults are all honored dynamically. `dyn` itself models the trait. |

How it works: the trait body is parsed (at the token level) into associated
types, requirements, and functions, and each function declaration into its
parts (name, parameters -- named, if they weren't -- qualifiers, return type).
From those, the macro writes out the whole struct: per function, the dispatch
(`__custom_f`: the impl's or the member; `__dispatch_f`: that or the default)
and the customization point object; `ref<S>`, with one member per function
calling `__dispatch_f` on `S` with the function's qualifiers added, plus the
defaults, re-injected verbatim as `this auto&& self` members; and `dyn`. Since
nothing is injected later, `-Xclang -ast-print` shows the complete
implementation.

Reflection decides conformance and resolves the associated types, which
`ref<S>` declares as `typename [: assoc(..., ^^S, ..., i) :]`. The function
declarations also become a class template `__spec<iterator, sentinel,
value_type>` whose parameters are the associated types. Instantiating it with
placeholders gives the *shape* of the trait: names, qualifiers, and which
return types are associated types. Deduction calls each function on Self and
fills in the associated types. Then `__spec<deduced...>` gives the *real*
signatures, which are used for checking.

(An earlier version generated `ref<S>`'s members per specialization, from a
`consteval` block. That was invisible in `-ast-print`, and nothing about
those members actually needed to be per-specialization.)

## Things the prototype shows

1. **Named conformance is exclusive.** If `impl<Trait, T>` exists, it is the
   only place looked. `Grid::begin()` returns a row index, so `Grid` doesn't
   model `Range` structurally. `Matrix` has the same member but an impl, so
   it does model `Range`, and the member is irrelevant. This fixes the "land
   grab" on names.
2. **Pseudo-signatures coerce.** `Predicate<int>` declares
   `operator()(Arg) const -> bool`. A predicate returning `Evil` (where
   `Evil && bool` does something perverse) gives a `bool` through the trait.
   So `p(i) && q(i)` in generic code means what it says. No
   *boolean-testable* is needed. `Shape::area` likewise returns `double`
   even when the type returns `float` or `int`.
3. **Defaults and overrides.** `Square::describe()` overrides the default.
   An impl can override a default too (`Matrix::empty`). Overrides survive
   type erasure.
4. **Conditional conformance and blanket impls** are just constrained
   partial specializations of `impl`:
   `template <models<Display> T> struct impl<Display, std::vector<T>>`.
   This is Swift's `extension Array: P where Element: P`.
5. **Trait templates.** `trait!(Predicate<class Arg>, {...})`.
   `Predicate<int>::dyn` is a `function_ref<bool(int) const>` that you get
   for free.
6. **Generic bodies are limited to the trait.** Inside
   `template <models<Range> R>`, `as<Range>(r)` exposes only `begin`, `end`,
   and `empty`. An algorithm can't use `r.size()` by accident and then break
   on `std::list`. This is not definition checking: errors appear at
   instantiation, not at definition. But the set of available operations is
   uniform across every `R`, which removes most of the reason for definition
   checking.

## The AI angle

A trait is a compact spec that a machine can check, and that suits generated
code well:

- **Conformance errors are precise and local.** `check<>` names the missing
  or ill-typed function and gives the deduced associated types, instead of a
  wall of template backtrace.
- **Generic code written against the trait-view can't depend on things the
  trait doesn't promise.** Agents writing generic code tend to over-fit to
  whichever concrete type they tested with.
- **One declaration replaces four hand-written things:** a concept, CPOs,
  type traits, and type erasure. Agents (and people) usually get at least
  one of those wrong.

## What a language feature would add over the library

- **Syntax.** `trait`/`concept struct`, `impl Trait for T`, and a name for
  Self.
- **An implicit trait-view in constrained contexts.** Inside
  `template <Range R>`, `r.begin()` would go through the trait. This was
  C++0x's behavior and the draft's `using concept`. The library needs
  `as<Range>(r)` (or macros).
- **Pattern constraints on associated types, with deduction:**
  `template <class T, class E, Range</value_type = expected<T, E>> R>`.
  A library can't deduce `T` and `E` through a concept.
- **Real definition checking**, using archetypes for the associated types.
- **Coherence.** `models<X, Range>` evaluated before `impl<Range, X>` is
  declared gets cached as false. It is the same IFNDR as specializing after
  instantiation, and a language feature would diagnose it.

## Prototype limitations

- An associated type must come from one of: the return type of a function
  whose parameters don't use associated types, a default, or a typedef in
  the impl.
- `operator()` is the only operator.
- Impls are static functions with an explicit object parameter. In-language
  they would be member-like, with `self`.
- Default bodies are not checked until they are used.

## Compiler fixes made along the way

1. Interpolating a reflected type with sugar that has no specifier of its own
   (`__remove_cv(T)` and other transform traits, `decltype`, pack indexing,
   or a qualified typedef/class name carried in the type) crashed in
   `TypeSpecLocFiller` (SemaType.cpp).
   Test: `interpolated-type-sugar.pass.cpp`.
2. Interpolating a placeholder deduced as another placeholder (a
   `decltype(auto)` function returning a call to an `auto` one) produced
   `auto`. `stripDeducedTypeSugar` now peels repeatedly (Reflection.cpp).
   This is covered by the same test.
3. A member template injected into a class *nested in* a class template
   specialization was substituted with the enclosing specialization's
   arguments (its `T` became the outer `A`). Class templates injected
   directly into a specialization had the same problem.
   `isInjectedIntoSpecialization` now handles member classes, and
   `HandleClassTemplateSpec` consults it (SemaTemplateInstantiate.cpp).
   Test: `inject-template-nested-class.pass.cpp`.
