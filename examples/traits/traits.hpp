// Copyright 2026 Jump Trading LLC
//
// traits.hpp -- a prototype of Rust-trait / Swift-protocol style
// customization for C++, built on reflection and token-sequence macros.
//
//   trait!(Range) {
//       typename iterator;                       // associated types
//       typename sentinel;
//       typename value_type = std::iter_value_t<iterator>;
//       requires std::sentinel_for<sentinel, iterator>;
//
//       auto begin() -> iterator;                // required
//       auto end() -> sentinel;
//       auto empty() -> bool {                   // provided (overridable)
//           return begin() == end();
//       }
//   }
//
// The functions are written as if they were members of the conforming type,
// Self. Self is a cv-qualified (never reference) object type, and a
// function's own qualifiers are *added* to it, as they would be to an
// implicit object parameter. So Range<V> and Range<V const> are different
// conformances, each with its own associated types -- both normally provided
// by the one const-overloaded set of members (or impl functions) that C++
// types already have.
//
// A type conforms structurally (it has the members), or explicitly, by
// specializing traits::impl<Trait, T> -- which then is the *only* place
// looked (named conformance: members of the same name are irrelevant).
// Provided functions are used when neither has the function.
//
// From one declaration, the trait gives you a namespace containing:
//   Range::models<T>              the concept (T may be a reference)
//   Range::check<T>()             the same, failing with the reason why not
//   Range::impl<T>                explicit conformance point to specialize
//   Range::begin(r)               a customization point object per function
//   Range::iterator<R>            an alias template per associated type
//   Range::ref<R>                 a proxy borrowing an R through the trait
//   Range::as(r)                  explicitly obtain that proxy (static dispatch)
//   Range::dyn                    a type-erased reference to anything that
//                                 conforms, for traits without associated
//                                 types (dynamic dispatch)
//
// Calls through any of these are coerced to the declared signature: a
// function declared to return bool returns bool.
//
// Reading the expansion
// ---------------------
// trait!(Range) {...} expands to a namespace Range containing struct __trait,
// all of it written out by the macro -- nothing is added later -- so
// `-fdump-macro-expansions` and `-Xclang -ast-print` show the whole
// implementation. For each function f declared in the trait:
//
//   __custom_f(o, args...)    the type's own f: its impl's, if it has an impl
//                             (and then only there), otherwise its member
//   __dispatch_f(o, args...)  (only if f has a default) __custom_f if viable,
//                             otherwise the default (ref<S>::__default_f)
//   f                         the customization point object: constrained on
//                             models, coerces signature, calls __custom_f /
//                             __dispatch_f
//
// and then:
//
//   ref<S>    S seen through the trait: one member per trait function, with
//             the declared signature (the coercion), calling __dispatch_f on
//             S with the function's qualifiers added; the defaults, as
//             __default_f members; and the associated
//             types, as `typename [: assoc(..., ^^S, ..., i) :]`.
//   dyn       a vtable with a slot per function, filled per type with a call
//             to __dispatch_f.
//
// Reflection is used only to decide conformance (models, check) and to
// resolve the associated types; the generated code is plain C++. That is the
// job of __spec<A...> (the trait's functions, with the associated types as
// template parameters: instantiated with placeholders it gives the trait's
// shape, with the resolved types its signatures), __requires_N (the
// requirements), and __assoc_default_N (associated type defaults).
#pragma once

#include <algorithm>
#include <array>
#include <debugging>
#include <memory>
#include <meta>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace traits {

using std::meta::info;
using std::meta::punctuator;
using std::meta::token_sequence;

template <class T>
using base_t = std::remove_cv_t<std::remove_reference_t<T>>;

template <int I>
struct _assoc;  // placeholder for the I-th associated type
template <int I>
struct _probe;  // distinct placeholder to detect which associated types are deducible

namespace detail {

// Preserve the object's constness, but copy an existing proxy rather than
// borrowing the proxy itself. In particular, ref<ref<R>> is just ref<R>.
template <template <class> class Ref, class T, class = std::remove_cvref_t<T>>
struct ref_for {
    using type = Ref<std::remove_reference_t<T>>;
};
template <template <class> class Ref, class T, class S>
struct ref_for<Ref, T, Ref<S>> {
    using type = Ref<S>;
};

// ------------------------------------------------------------- parsing ----

struct item {
    enum kind_t { assoc, req, fn } kind;
    token_sequence name{};       // assoc: its name; fn: the function name ('f', 'operator()')
    std::string_view logical{};  // its name for generated entities ("call" for operator())
    bool is_call = false;        // fn: is operator()
    token_sequence decl{};       // fn: raw declaration without body; req: the expression
    info fn_decl{};              // fn: parsed declaration description
    token_sequence body{};       // fn: the body (with braces), if any
    token_sequence dflt{};       // assoc: default, if any
};

consteval auto parse(token_sequence ts, token_sequence head) -> std::vector<item> {
    // strip the enclosing braces
    if (ts.starts_with(punctuator::left_brace)) {
        ts.remove_prefix(1);
        ts.remove_suffix(1);
    }

    std::meta::list_builder scope(^^{ , });
    scope += head;

    std::vector<item> items;
    while (!ts.empty()) {
        if (ts[0] == ^^{ typename }) {
            size_t semi = ts.balanced_find(punctuator::semicolon);
            if (semi == ts.npos) {
                std::consteval_error_str("trait", "missing ';' after associated type");
            }
            auto toks = ts.subseq(1, semi - 1);
            item it{.kind = item::assoc};
            it.name = toks.subseq(0, 1);
            it.logical = identifier_of(toks[0]);
            if (toks.size() > 1) {
                if (toks[1] != punctuator::equals) {
                    std::consteval_error_str("trait", "expected 'typename name [= default];'");
                }
                it.dflt = toks.subseq(2);
            }
            scope += ^^{ class ${ it.name } };
            items.push_back(it);
            ts.remove_prefix(semi + 1);
        }
        else if (ts[0] == ^^{ requires }) {
            size_t semi = ts.balanced_find(punctuator::semicolon);
            if (semi == ts.npos) {
                std::consteval_error_str("trait", "missing ';' after requires");
            }
            items.push_back({.kind = item::req, .decl = ts.subseq(1, semi - 1)});
            ts.remove_prefix(semi + 1);
        }
        else {
            auto [decl, rest] = std::meta::parse_declaration(ts, {.enclosing_template = scope});
            item it{.kind = item::fn, .fn_decl = decl};
            it.decl = ts.subseq(0, ts.size() - rest.size());

            if (is_operator_function(decl)) {
                if (operator_of(decl) != std::meta::operators::op_parentheses) {
                    std::consteval_error_str("trait", "the only operator supported is operator()");
                }
                it.is_call = true;
                it.logical = "call";
                it.name = ^^{ operator() };
            }
            else {
                it.logical = identifier_of(decl);
                it.name = token_sequence{std::meta::id(it.logical)};
            }

            if (rest.starts_with(punctuator::semicolon)) {
                ts = rest.subseq(1);
            }
            else if (rest.starts_with(punctuator::left_brace)) {
                if (it.is_call) {
                    std::consteval_error_str("trait", "a default operator() is not supported");
                }
                size_t rbrace = rest.balanced_find(punctuator::right_brace, 1);
                it.body = rest.subseq(0, rbrace + 1);
                ts = rest.subseq(rbrace + 1);
                if (ts.starts_with(punctuator::semicolon)) {
                    ts.remove_prefix(1);
                }
            }
            else {
                std::consteval_error_str("trait", "expected ';' or '{' after function declaration");
            }
            items.push_back(it);
        }
    }
    return items;
}

// ----------------------------------------------------------- reflection ---

// The member of a generated trait struct named by the pieces of an identifier:
// member(trait, "__result_", "begin") is Trait::__result_begin.
template <class... Ts>
consteval auto member(info cls, Ts const&... parts) -> std::optional<info> {
    return lookup(
        cls, identifier_of(std::meta::id(parts...)), std::meta::access_context::unchecked());
}

// The functions declared in a trait (in an instantiation of its __spec).
consteval auto functions_of(info spec) -> std::vector<info> {
    return interface_of(spec, std::meta::access_context::unchecked());
}

// The object expression's type for a member declared in the trait with the
// given qualifiers, invoked on Self: the qualifiers are *added* to Self, just
// as the implicit object parameter of a member function would be.
consteval auto object_type(info self, info m) -> info {
    info t = self;
    if (is_const(m)) {
        t = add_const(t);
    }
    if (is_volatile(m)) {
        t = add_volatile(t);
    }
    return is_rvalue_reference_qualified(m) ? add_rvalue_reference(t) : add_lvalue_reference(t);
}

// The name used for a trait function's generated entities: its identifier,
// or "call" for operator().
consteval auto logical_name(info m) -> std::string_view {
    if (is_operator_function(m)) {
        if (operator_of(m) != std::meta::operators::op_parentheses) {
            std::consteval_error_str("trait", "the only operator supported is operator()");
        }
        return "call";
    }
    return identifier_of(m);
}

// The types a trait function is called with on Self: the object (Self, with
// the function's qualifiers added), then its parameters.
consteval auto call_types(info self, info m) -> std::vector<info> {
    std::vector<info> types = {object_type(self, m)};
    for (info p : parameters_of(m)) {
        types.push_back(type_of(p));
    }
    return types;
}

// Is `name(args...)` dispatchable?
consteval auto viable(info trait, std::string_view name, std::span<info const> args) -> bool {
    return can_substitute(*member(trait, "__result_", name), args);
}

consteval auto has_default(info trait, std::string_view name) -> bool {
    return member(trait, "__dispatch_", name).has_value();
}

// What the generated code tells the library about a trait: the names of its
// associated types, and the spelling of its requirements.
struct desc {
    std::vector<std::string_view> assoc;
    std::vector<std::string_view> reqs;
};

struct resolution {
    std::vector<info> assoc;  // the associated types for Self
    info spec{};              // __spec<assoc...>
    std::string error;        // empty if satisfied
};

// The pieces of a diagnostic, run together.
template <class... Ts>
consteval auto cat(Ts const&... parts) -> std::string {
    std::string s;
    ((s += std::string_view(parts)), ...);
    return s;
}

consteval auto resolve(info trait, info self, desc const& d) -> resolution {
    auto const& names = d.assoc;
    resolution res;
    size_t const N = names.size();
    std::vector<info> placeholders, probes, assoc(N);
    auto fail = [&](std::string msg) {
        res.assoc = assoc;
        res.error =
            cat(display_string_of(parent_of(trait)), "<", display_string_of(self), ">: ", msg);
        return res;
    };
    for (size_t i = 0; i < N; ++i) {
        auto idx = std::meta::reflect_constant(int(i));
        placeholders.push_back(substitute(^^_assoc, {idx}));
        probes.push_back(substitute(^^_probe, {idx}));
    }

    info spec_tmpl = *member(trait, "__spec");
    auto impl_tmpl = member(trait, "__impl");
    if (!impl_tmpl) {
        impl_tmpl = member(parent_of(trait), "impl");
    }
    info impl_t = substitute(*impl_tmpl, {remove_cv(self)});

    // 1. Associated types named explicitly by an impl.
    if (is_complete_type(impl_t)) {
        for (size_t i = 0; i < N; ++i) {
            auto m = lookup(impl_t, names[i], std::meta::access_context::unchecked());
            if (m && is_type(*m)) {
                assoc[i] = dealias(*m);
            }
        }
    }

    // 2. Deduced from the return types of the required functions.
    if (N > 0) {
        auto fns_a = functions_of(substitute(spec_tmpl, placeholders));
        auto fns_p = functions_of(substitute(spec_tmpl, probes));
        for (size_t k = 0; k < fns_a.size(); ++k) {
            info m = fns_a[k];
            info deducer = *member(trait, "__deduce_", k);
            auto deducible = extract<std::vector<info>>(
                substitute(deducer, {return_type_of(fns_p[k])}));
            size_t first_unresolved = N;
            for (size_t i = 0; i < deducible.size(); ++i) {
                if (assoc[i] == info{} && deducible[i] != info{}
                    && dealias(deducible[i]) == probes[i]) {
                    first_unresolved = i;
                    break;
                }
            }
            if (first_unresolved == N) {
                continue;
            }

            auto name = logical_name(m);
            auto pa = parameters_of(m);
            auto pp = parameters_of(fns_p[k]);
            for (size_t j = 0; j < pa.size(); ++j) {
                if (dealias(type_of(pa[j])) != dealias(type_of(pp[j]))) {
                    return fail(cat("cannot deduce '",
                        names[first_unresolved],
                        "' from '",
                        name,
                        "' since its parameters use associated types"));
                }
            }
            auto args = call_types(self, m);
            if (!viable(trait, name, args)) {
                if (has_default(trait, name)) {
                    continue;
                }
                return fail(cat(
                    "no viable '", name, "' (needed to deduce '", names[first_unresolved], "')"));
            }
            info actual = dealias(substitute(*member(trait, "__result_", name), args));
            auto deduced = extract<std::vector<info>>(substitute(deducer, {actual}));
            for (size_t i = 0; i < deduced.size(); ++i) {
                if (assoc[i] == info{} && deduced[i] != info{}
                    && dealias(deduced[i]) != placeholders[i]) {
                    assoc[i] = dealias(deduced[i]);
                }
            }
        }
    }

    // 3. Associated types named on Self (structural conformance only).
    if (!is_complete_type(impl_t) && is_class_type(remove_cv(self))) {
        info base_self = remove_cv(self);
        for (size_t i = 0; i < N; ++i) {
            if (assoc[i] != info{}) {
                continue;
            }
            auto m = lookup(base_self, names[i], std::meta::access_context::unchecked());
            if (m && is_type(*m)) {
                assoc[i] = dealias(*m);
            }
        }
    }

    // 4. Defaults, in declaration order.
    for (size_t i = 0; i < N; ++i) {
        if (assoc[i] != info{}) {
            continue;
        }
        auto dflt = member(trait, "__assoc_default_", names[i]);
        std::vector<info> prev(assoc.begin(), assoc.begin() + i);
        if (!dflt || !can_substitute(*dflt, prev)) {
            return fail(cat("cannot determine associated type '", names[i], "'"));
        }
        assoc[i] = dealias(substitute(*dflt, prev));
    }

    // 5. Requirements on the associated types.
    for (size_t k = 0; k < d.reqs.size(); ++k) {
        if (!extract<bool>(substitute(*member(trait, "__requires_", k), assoc))) {
            std::string msg = cat("requirement '", d.reqs[k], "' not satisfied with");
            for (size_t i = 0; i < N; ++i) {
                msg += cat(" ", names[i], "=", display_string_of(assoc[i]));
            }
            return fail(msg);
        }
    }

    // 6. Every function, with its real signature, must be callable on Self and
    //    its result convertible to the declared return type.
    res.spec = substitute(spec_tmpl, assoc);
    for (info m : functions_of(res.spec)) {
        auto name = logical_name(m);
        auto args = call_types(self, m);
        if (!viable(trait, name, args)) {
            if (has_default(trait, name)) {
                continue;  // the default body will be used
            }
            return fail(cat("no viable '", name, "' for ", display_string_of(args[0])));
        }
        info r = dealias(substitute(*member(trait, "__result_", name), args));
        info ret = return_type_of(m);
        if (!is_void_type(ret) && !is_convertible_type(r, ret)) {
            return fail(cat("'",
                name,
                "' returns ",
                display_string_of(r),
                ", which is not convertible to ",
                display_string_of(ret)));
        }
    }

    res.assoc = assoc;
    return res;
}

template <size_t N>
struct cached_resolution {
    std::array<info, N> assoc{};
    char const* error = nullptr;
};

template <size_t N>
consteval auto resolve_cached(info trait, info self, desc const& d) -> cached_resolution<N> {
    resolution r = resolve(trait, self, d);
    cached_resolution<N> out;
    for (size_t i = 0; i < r.assoc.size(); ++i) {
        out.assoc[i] = r.assoc[i];
    }
    if (!r.error.empty()) {
        out.error = std::define_static_string(r.error);
    }
    return out;
}

consteval auto check_cached(char const* error) -> bool {
    if (error) {
        std::consteval_error_str("trait-not-satisfied", error);
    }
    return true;
}

// ------------------------------------------------------- the trait macro --

consteval auto comma_join(std::initializer_list<token_sequence> parts) -> token_sequence {
    std::meta::list_builder b(^^{ , });
    for (auto const& p : parts) {
        b += p;
    }
    return b;
}

consteval auto spec_head_of(token_sequence assoc_params) -> token_sequence {
    return assoc_params.empty() ? ^^{ class... } : assoc_params;
}

// trait!(Name) {...} or trait!(Name<class T, ...>) {...}
consteval auto generate(token_sequence name, token_sequence body) -> token_sequence {
    // A trait template: Name<head>.
    token_sequence base = name.subseq(0, 1), head, head_args;
    bool is_template = name.size() > 1;
    if (is_template) {
        if (name[1] != punctuator::less || !name.ends_with(punctuator::greater)) {
            std::consteval_error_str("trait", "expected 'Name' or 'Name<template-parameters>'");
        }
        head = name.subseq(2, name.size() - 3);
        head_args = std::meta::template_argument_list_for(std::meta::parse_template_head(head));
    }

    std::vector<item> items = parse(body, head);

    token_sequence trait_inst = is_template ? ^^{ __trait<$head_args> } : ^^{ __trait };
    token_sequence impl_decl =
        is_template ? ^^{ template <class T, $head> struct impl; } : ^^{ template <class T> struct impl; };
    token_sequence impl_alias =
        is_template ? ^^{ template <class T> using __impl = impl<T, $head_args>; } : ^^{};
    token_sequence impl_name = is_template ? ^^{ __impl } : ^^{ impl };

    std::meta::list_builder assoc_params(^^{ , }), assoc_names(^^{ , }), req_texts(^^{ , });
    std::meta::list_builder deduce_params(^^{ , }), deduce_ret(^^{ , });
    std::meta::list_builder pre_checks(^^{ && }), assoc_checks(^^{ && }), post_checks(^^{ && });
    std::meta::list_builder assoc_lookup_args(^^{ , });
    std::vector<std::string_view> assoc_id_names;
    token_sequence defaults, spec_members, dispatchers;
    token_sequence ns_aliases, ns_cpos, assoc_helpers;
    token_sequence ref_assoc, ref_members, ref_defaults;
    token_sequence dyn_slots, dyn_inits, dyn_members;
    token_sequence reqs;
    int nreqs = 0;
    size_t nassoc = 0;
    token_sequence prev_params;  // "class a, class b" for assoc declared so far
    std::vector<std::string_view> seen_fns;

    for (item const& it : items) {
        if (it.kind == item::assoc) {
            if (!it.dflt.empty()) {
                defaults += ^^{
                    template <$prev_params>
                    using ${ std::meta::id("__assoc_default_", it.logical) } = ${ it.dflt };
                };
            }
            size_t index = nassoc++;
            assoc_id_names.push_back(it.logical);
            ref_assoc += ^^{
                using ${ it.name } = typename [: __resolved<S>.assoc[$index] :];
            };
            assoc_params += ^^{ class ${ it.name } };
            deduce_params += ^^{ class ${ it.name } = ::traits::_assoc<$index> };
            deduce_ret += ^^{ ^^${ it.name } };
            prev_params = assoc_params;
            assoc_names += std::meta::str_lit(it.logical);
            auto has_id = std::meta::id("has_associated_type_", it.logical);
            auto get_id = std::meta::id("__assoc_", it.logical);
            token_sequence s_params = comma_join({^^{ class S }, head});
            token_sequence s_args = comma_join({^^{ S }, head_args});
            token_sequence r_params = comma_join({head, ^^{ class R }});
            assoc_helpers += ^^{
                template <$s_params>
                concept $has_id =
                    ($trait_inst::template __resolved<S>.assoc[$index] != ::std::meta::info{});
                template <$s_params>
                    requires $has_id<$s_args>
                using $get_id =
                    typename [: $trait_inst::template __resolved<S>.assoc[$index] :];
            };
            assoc_checks += ^^{ $has_id<$s_args> };
            assoc_lookup_args += ^^{ $get_id<$s_args> };
            ns_aliases += ^^{
                template <$r_params>
                using ${ it.name } =
                    typename $trait_inst::template ref<std::remove_reference_t<R>>::${ it.name };
            };
        }
    }

    // Each requirement sees all of the associated types (it may name one
    // declared after it).
    for (item const& it : items) {
        if (it.kind != item::req) {
            continue;
        }
        reqs += ^^{
            template <${ spec_head_of(assoc_params) }>
            static constexpr bool ${ std::meta::id("__requires_", nreqs++) } = ${ it.decl };
        };
        req_texts += std::meta::str_lit(std::meta::stringize(it.decl));
        post_checks += ^^{ (${ it.decl }) };
    }

    // How many functions share each name (a dyn's slots need distinct names).
    auto count = [&](std::string_view logical) {
        return std::ranges::count_if(
            items, [&](item const& it) { return it.kind == item::fn && it.logical == logical; });
    };
    auto fn_has_default = [&](std::string_view logical) {
        return std::ranges::any_of(items, [&](item const& it) {
            return it.kind == item::fn && it.logical == logical && !it.body.empty();
        });
    };

    // Map each associated type A -> A<R> (or A<head_args..., R>) for CPOs.
    std::vector<std::pair<std::string_view, token_sequence>> assoc_to_R;
    for (std::string_view aname : assoc_id_names) {
        assoc_to_R.emplace_back(
            aname, ^^{ ${ std::meta::id(aname) }<${ comma_join({head_args, ^^{ R }}) }> });
    }

    // Per-logical-name CPO operator() overloads (accumulated across overloads).
    std::vector<std::pair<std::string_view, token_sequence>> cpo_ops;
    auto add_cpo_op = [&](std::string_view logical, token_sequence op) {
        for (auto& [cpo_name, ops] : cpo_ops) {
            if (cpo_name == logical) {
                ops += op;
                return;
            }
        }
        cpo_ops.emplace_back(logical, op);
    };

    for (int k = 0; item const& it : items) {
        if (it.kind != item::fn) {
            continue;
        }
        spec_members += it.decl + ^^{ ; };

        // The pieces of the function, from its parsed declaration description.
        token_sequence params = std::meta::parameter_list_for(it.fn_decl, {.defaults = false});
        token_sequence params_def = std::meta::parameter_list_for(it.fn_decl, {.defaults = true});
        token_sequence args = std::meta::argument_list_for(it.fn_decl);
        token_sequence ptypes = std::meta::parameter_types_for(it.fn_decl);
        token_sequence ret = std::meta::return_type_for(it.fn_decl);
        bool fn_const = is_const(it.fn_decl);
        bool fn_volatile = is_volatile(it.fn_decl);
        bool fn_rvalue = is_rvalue_reference_qualified(it.fn_decl);

        // The object's type: Self, with the function's qualifiers added.
        auto object = [&](token_sequence self) {
            return self + (fn_const ? ^^{ const } : ^^{})
                 + (fn_volatile ? ^^{ volatile } : ^^{}) + (fn_rvalue ? ^^{ && } : ^^{ & });
        };
        auto dispatch =
            std::meta::id(fn_has_default(it.logical) ? "__dispatch_" : "__custom_", it.logical);
        auto f = it.name;

        if (nassoc > 0) {
            auto impl_id = std::meta::id("__deduce_impl_", k);
            dispatchers += ^^{
                template <$deduce_params>
                static consteval auto $impl_id(::std::type_identity<$ret>)
                    -> ::std::vector<::std::meta::info> {
                    return { $deduce_ret };
                }
                static consteval auto $impl_id(...)
                    -> ::std::vector<::std::meta::info> {
                    return {};
                }
                template <class Actual>
                static constexpr auto ${ std::meta::id("__deduce_", k) } =
                    $impl_id(::std::type_identity<Actual>{});
            };
        }

        // Build concept checks for this function (for native diagnostics).
        bool params_use_assoc = std::ranges::any_of(assoc_id_names, [&](std::string_view aname) {
            return std::meta::parameters_mention(it.fn_decl, aname);
        });
        token_sequence req_params = comma_join({^^{ ${ object(^^{ S }) } self }, params});
        token_sequence req_impl_args =
            comma_join({^^{ static_cast<${ object(^^{ S }) }>(self) }, args});
        token_sequence req_call_types = comma_join({object(^^{ S }), ptypes});
        token_sequence impl_t_expr =
            ^^{ impl<${ comma_join({^^{ ::traits::base_t<S> }, head_args}) }> };
        token_sequence mem_call = it.is_call
            ? ^^{ static_cast<${ object(^^{ S }) }>(self)($args) }
            : ^^{ static_cast<${ object(^^{ S }) }>(self).$f($args) };
        if (!fn_rvalue && !it.is_call) {
            mem_call = ^^{ self.$f($args) };
        }
        else if (!fn_rvalue && it.is_call) {
            mem_call = ^^{ self($args) };
        }
        token_sequence impl_call = ^^{ $impl_t_expr::$f($req_impl_args) };
        token_sequence has_impl_expr = ^^{ $trait_inst::template __has_impl<S> };
        if (it.body.empty()) {
            token_sequence exist_check = ^^{
                (!$has_impl_expr || requires($req_params) { $impl_call; })
                && ($has_impl_expr || requires($req_params) { $mem_call; })
            };
            if (params_use_assoc) {
                post_checks += exist_check;
            }
            else {
                pre_checks += exist_check;
            }
        }
        if (ret != ^^{ void }) {
            token_sequence result_t =
                ^^{ typename $trait_inst::template ${ std::meta::id("__result_", it.logical) }<
                    $req_call_types> };
            token_sequence conv_check = it.body.empty()
                ? ^^{ ::std::convertible_to<$result_t, $ret> }
                : ^^{ (!requires { $result_t; } || ::std::convertible_to<$result_t, $ret>) };
            post_checks += conv_check;
        }

        // CPO operator() for this overload, calling __dispatch_<name> directly.
        info cpo_decl = std::meta::respell(it.fn_decl, assoc_to_R);
        token_sequence cpo_params =
            comma_join({^^{ R&& r }, std::meta::parameter_list_for(cpo_decl, {.defaults = true})});
        token_sequence cpo_args =
            comma_join({^^{ static_cast<${ object(^^{ std::remove_reference_t<R> }) }>(r) }, args});
        token_sequence cpo_ret = std::meta::return_type_for(cpo_decl);
        token_sequence cpo_head =
            is_template ? ^^{ template <class R> requires models<R, $head_args> }
                        : ^^{ template <models R> };
        add_cpo_op(it.logical, ^^{
                $cpo_head
                [[maybe_unused]] constexpr auto operator()($cpo_params) const -> $cpo_ret {
                    return $trait_inst::$dispatch($cpo_args);
                }
            });

        token_sequence ref_args =
            comma_join({^^{ static_cast<${ object(^^{ S }) }>(*__p) }, args});
        ref_members += ^^{
            constexpr auto $f($params_def) const -> $ret {
                return __trait::$dispatch($ref_args);
            }
        };

        if (!it.body.empty()) {
            ref_defaults += ^^{
                constexpr auto ${ std::meta::id("__default_", it.logical) }($params) const
                    -> $ret ${ it.body }
            };
        }

        // dyn: a slot per function, filled per type with a call to its dispatch.
        auto slot = count(it.logical) == 1 ? std::meta::id(it.logical)
                                           : std::meta::id(it.logical, "_", k);
        token_sequence erased = fn_const ? ^^{ void const* } : ^^{ void* };
        token_sequence cast = fn_const ? ^^{ T const* } : ^^{ T* };
        token_sequence slot_params = comma_join({erased + ^^{ __obj }, params});
        token_sequence slot_args =
            comma_join({^^{ static_cast<${ object(^^{ T }) }>(*static_cast<$cast>(__obj)) }, args});
        token_sequence vt_args = comma_join({^^{ __obj }, args});
        dyn_slots += ^^{ $ret (*$slot)($slot_params); };
        dyn_inits += ^^{
            .$slot = +[]($slot_params) -> $ret { return __trait::$dispatch($slot_args); },
        };
        dyn_members += ^^{
            constexpr auto $f($params_def) const -> $ret { return __vt->$slot($vt_args); }
        };
        ++k;

        // The rest is per name (it serves every overload).
        if (std::ranges::contains(seen_fns, it.logical)) {
            continue;
        }
        seen_fns.push_back(it.logical);

        auto n = [&](std::string_view prefix) { return std::meta::id(prefix, it.logical); };
        token_sequence impl_fn = ^^{ $impl_name<::traits::base_t<O>>::$f };
        token_sequence via_impl = ^^{ $impl_fn(static_cast<O&&>(o), static_cast<A&&>(a)...) };
        token_sequence via_member = ^^{ static_cast<O&&>(o).$f(static_cast<A&&>(a)...) };
        if (it.is_call) {
            via_member = ^^{ static_cast<O&&>(o)(static_cast<A&&>(a)...) };
        }
        token_sequence via_default = ^^{
            ref<std::remove_reference_t<O>>{o}.${ n("__default_") }(static_cast<A&&>(a)...)
        };

        // __custom_f: the type's own implementation -- its impl, if it has one
        // (exclusively), otherwise its member. __dispatch_f: that, or the default.
        dispatchers += ^^{
            template <class O, class... A>
                requires (__has_impl<O>
                    ? requires(O&& o, A&&... a) { $via_impl; }
                    : requires(O&& o, A&&... a) { $via_member; })
            static constexpr auto ${ n("__custom_") }(O&& o, A&&... a) -> decltype(auto) {
                if constexpr (__has_impl<O>) {
                    return $via_impl;
                }
                else {
                    return $via_member;
                }
            }
            template <class O, class... A>
            using ${ n("__result_") } =
                decltype(${ n("__custom_") }(std::declval<O>(), std::declval<A>()...));
        };
        if (fn_has_default(it.logical)) {
            dispatchers += ^^{
                template <class O, class... A>
                static constexpr auto ${ n("__dispatch_") }(O&& o, A&&... a) -> decltype(auto) {
                    if constexpr (requires {
                            ${ n("__custom_") }(static_cast<O&&>(o), static_cast<A&&>(a)...);
                        }) {
                        return ${ n("__custom_") }(static_cast<O&&>(o), static_cast<A&&>(a)...);
                    }
                    else {
                        return $via_default;
                    }
                }
            };
        }

    }

    for (auto const& [logical, ops] : cpo_ops) {
        if (is_template) {
            auto cpo_t = std::meta::id("__cpo_", logical);
            ns_cpos += ^^{
                template <$head>
                struct $cpo_t {
                    $ops
                };
                template <$head>
                inline constexpr $cpo_t<$head_args> ${ std::meta::id(logical) }{};
            };
        }
        else {
            ns_cpos += ^^{
                inline constexpr struct {
                    $ops
                } ${ std::meta::id(logical) }{};
            };
        }
    }

    token_sequence spec_head = spec_head_of(assoc_params);
    token_sequence template_head = is_template ? ^^{ template <$head> } : ^^{};

    // A type-erased reference to anything conforming -- for a trait without
    // associated types (which would differ from type to type).
    token_sequence dyn = ^^{
        struct dyn {
            struct __vtable {
                $dyn_slots
            };
            template <class T>
            static constexpr __vtable __vtable_for = {$dyn_inits};

            void* __obj;
            __vtable const* __vt;

            template <class T>
                requires(!std::same_as<std::remove_cvref_t<T>, dyn>)
                    && __satisfied<std::remove_reference_t<T>>
            constexpr dyn(T& t)
                : __obj(const_cast<void*>(static_cast<void const*>(std::addressof(t))))
                , __vt(&__vtable_for<T>) {}

            $dyn_members
        };
    };

    token_sequence pre_ts = pre_checks;
    token_sequence post_ts = post_checks;
    token_sequence pre_expr = pre_ts.empty() ? ^^{ true } : pre_ts;
    token_sequence post_expr = post_ts.empty() ? ^^{ true } : post_ts;
    token_sequence s_params = comma_join({^^{ class S }, head});
    token_sequence t_params = comma_join({^^{ class T }, head});
    token_sequence detail_concept, models_body;
    if (nassoc > 0) {
        token_sequence detail_params = comma_join({^^{ class S }, head, assoc_params});
        token_sequence detail_args = comma_join({^^{ S }, head_args, assoc_lookup_args});
        detail_concept = ^^{
            $assoc_helpers
            template <$detail_params>
            concept __models_detail = $post_expr;
        };
        models_body = ^^{ $pre_expr && $assoc_checks && __models_detail<$detail_args> };
    }
    else {
        models_body = ^^{ $pre_expr && $post_expr };
    }

    token_sequence as_head = is_template
        ? ^^{ template <$head, class T> requires models<T, $head_args> }
        : ^^{ template <models T> };
    token_sequence ns_api = ^^{
        $detail_concept
        template <$s_params>
        concept __models = $models_body;

        template <$t_params>
        concept models = __models<${ comma_join({^^{ std::remove_reference_t<T> }, head_args}) }>;

        template <$t_params>
        consteval auto check() -> bool {
            return ::traits::detail::check_cached(
                $trait_inst::template __resolved<std::remove_reference_t<T>>.error);
        }

        $as_head
        using ref = typename ::traits::detail::ref_for<$trait_inst::template ref, T>::type;

        $as_head
        constexpr auto as(T& t) -> ref<${ comma_join({head_args, ^^{ T }}) }> {
            return t;
        }

        $ns_aliases
        $ns_cpos
        ${ nassoc == 0 ? ^^{ $template_head using dyn = typename $trait_inst::dyn; } : ^^{} }
    };

    return ^^{
        namespace $base {
            $impl_decl

            $template_head
            struct __trait {
                $impl_alias

                template <class O>
                static constexpr bool __has_impl =
                    requires { sizeof($impl_name<::traits::base_t<O>>); };

                static consteval auto __desc() -> ::traits::detail::desc {
                    return { { $assoc_names }, { $req_texts } };
                }

                template <$spec_head>
                struct __spec { $spec_members };

                $reqs

                $defaults
                $dispatchers

                template <class S>
                static constexpr auto __resolved =
                    ::traits::detail::resolve_cached<$nassoc>(dealias(^^__trait), ^^S, __desc());

                // S viewed through the trait. Its associated types are those of
                // S's conformance; its functions call the trait's dispatch, which
                // finds S's impl, its member, or the default.
                template <class S>
                struct ref {
                    static_assert(::traits::detail::check_cached(__resolved<S>.error));
                    S* __p;
                    constexpr ref(S& s) : __p(std::addressof(s)) {}
                    ref(S&&) = delete;
                    $ref_assoc
                    $ref_members
                    $ref_defaults
                };

                template <class S>
                static constexpr bool __satisfied = (__resolved<S>.error == nullptr);

                ${ nassoc == 0 ? dyn : ^^{} }
            };

            $ns_api
        }
    };
}

}  // namespace detail
}  // namespace traits

__macro trait(std::meta::token_sequence name, std::meta::token_sequence body) {
    return ::traits::detail::generate(name, body);
}
