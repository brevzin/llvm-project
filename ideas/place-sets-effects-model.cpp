// Copyright Jump Trading LLC
// Finite experiment for place-sets-effects.md. No actual borrows or invalid memory.
// Compile as ordinary C++26, with assertions enabled (not -flifetime-checking).

#include <algorithm>
#include <array>
#include <cassert>
#include <compare>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#ifdef NDEBUG
#error This experiment uses assertions to cross-check the results
#endif

namespace {
// One mutable handle p and two independent, always populated buffers.
// 'a'/'b': borrow fresh. 'A'/'B': replace storage. 'r': read through p.
enum Target { A, B, stale, error };
constexpr std::string_view alphabet = "abABr";

constexpr Target step(Target p, char event) {
    if (p == error) return error;
    switch (event) {
    case 'a': return A;
    case 'b': return B;
    case 'A': return p == A ? stale : p;
    case 'B': return p == B ? stale : p;
    case 'r': return p == stale ? error : p;
    }
    std::unreachable();
}

// A summary of an ordered body. The mask is for *other* loans that predate
// the call; it is not enough to determine the validity of the final p.
struct Summary {
    std::array<Target, 3> out{A, B, stale};
    unsigned kills = 0;
    auto operator<=>(const Summary&) const = default;
};

Summary summarize(std::string_view word) {
    Summary s;
    for (char e : word) {
        for (auto& t : s.out) t = step(t, e);
        if (e == 'A') s.kills |= 1;
        if (e == 'B') s.kills |= 2;
    }
    return s;
}

// Compose two already summarized helpers, without seeing their bodies.
Summary then(Summary first, const Summary& second) {
    for (auto& p : first.out)
        if (p != error) p = second.out[p];
    first.kills |= second.kills;
    return first;
}

enum Tail { nothing, read_p, read_old_a, read_old_b, replace_a_read_p, replace_b_read_p };
bool accepts(const Summary& s, Target start, Tail tail) {
    if (s.out[start] == error) return false;
    switch (tail) {
    case nothing: return true;
    case read_p: return s.out[start] != stale;
    case read_old_a: return !(s.kills & 1);
    case read_old_b: return !(s.kills & 2);
    case replace_a_read_p: return s.out[start] == B;
    case replace_b_read_p: return s.out[start] == A;
    }
    std::unreachable();
}

// Independent oracle: give each replacement a new generation and save a
// concrete (buffer, generation) pair on each borrow.
bool execute(std::string_view word, Target start, Tail tail) {
    assert(start == A || start == B);
    unsigned generation[2] = {};
    int p = start;
    unsigned saved = 0;
    for (char e : word) {
        switch (e) {
        case 'a':
            p = 0;
            saved = generation[p];
            break;
        case 'b':
            p = 1;
            saved = generation[p];
            break;
        case 'A': ++generation[0]; break;
        case 'B': ++generation[1]; break;
        case 'r':
            if (generation[p] != saved) return false;
            break;
        }
    }
    switch (tail) {
    case nothing: return true;
    case read_p: return generation[p] == saved;
    case read_old_a: return generation[0] == 0;
    case read_old_b: return generation[1] == 0;
    case replace_a_read_p: ++generation[0]; return generation[p] == saved;
    case replace_b_read_p: ++generation[1]; return generation[p] == saved;
    }
    std::unreachable();
}

// If the interface promises counts but no order, any permutation is legal.
bool unordered(std::string events, Target p, Tail tail) {
    std::ranges::sort(events);
    do {
        if (!execute(events, p, tail)) return false;
    } while (std::ranges::next_permutation(events).found);
    return true;
}

// If it only promises which actions may occur, consider all finite sequences,
// not just four unrolls. Any reachable state is a potential normal exit.
bool repeatable(std::string_view events, Target start, Tail tail) {
    if (tail == read_old_a && events.contains('A')) return false;
    if (tail == read_old_b && events.contains('B')) return false;
    std::set<Target> reachable{start};
    bool changed;
    do {
        changed = false;
        for (Target p : reachable) {
            if (p == error || !accepts(Summary{}, p, tail)) return false;
            for (char e : events) changed |= reachable.insert(step(p, e)).second;
        }
    } while (changed);
    return true;
}

// Now change the boundary: the *whole word* is one callback. Its internal
// order is known. Can a wrapper safely call it any positive number of times?
// Reaching the same target again adds no information: old-loan kills are
// idempotent and each return has already been checked for this continuation.
bool repeat_callback(const Summary& s, Target start, Tail tail) {
    bool seen[3] = {};
    while (!seen[start]) {
        seen[start] = true;
        if (!accepts(s, start, tail)) return false;
        start = s.out[start];
    }
    return true;
}

struct Counts {
    int cases = 0, safe = 0, order_free = 0, any_count = 0, all_inputs = 0;
    int repeated = 0, optional = 0, zero_or_more = 0;
    std::set<Summary> summaries;
};

void enumerate(std::string word, Counts& c) {
    if (!word.empty()) {
        auto s = summarize(word);
        c.summaries.insert(s);
        std::string_view w = word;
        for (std::size_t i = 0; i <= w.size(); ++i)
            assert(then(summarize(w.substr(0, i)), summarize(w.substr(i))) == s);
        for (Target start : {A, B}) {
            for (Tail tail :
                 {nothing, read_p, read_old_a, read_old_b, replace_a_read_p, replace_b_read_p}) {
                bool safe = execute(word, start, tail);
                bool bag = unordered(word, start, tail);
                bool star = repeatable(word, start, tail);
                assert(safe == accepts(s, start, tail));
                assert(!star || bag);
                assert(!bag || safe);
                bool repeated = repeat_callback(s, start, tail);
                // Three possible non-error boundary states. By a fourth
                // invocation we must have repeated one of them.
                assert(repeated == (safe && execute(word + word, start, tail) &&
                                    execute(word + word + word, start, tail)));
                assert(!star || repeated);
                bool skip = execute("", start, tail);
                c.repeated += repeated;
                c.optional += safe && skip;
                c.zero_or_more += repeated && skip;
                ++c.cases;
                c.safe += safe;
                c.order_free += bag;
                c.any_count += star;
                // Reject an entire body if *either* live input fails. Still
                // give the caller the exact post-state of accepted bodies.
                c.all_inputs += safe && s.out[A] != error && s.out[B] != error;
            }
        }
    }
    if (word.size() < 4)
        for (char e : alphabet) enumerate(word + e, c);
}
} // namespace

int main() {
    Counts c;
    enumerate("", c);
    std::printf("cases=%d safe=%d summaries=%zu\n", c.cases, c.safe, c.summaries.size());
    std::printf("ordered=%d unordered=%d arbitrary_repetition=%d universal_entry=%d\n", c.safe,
                c.order_free, c.any_count, c.all_inputs);
    std::printf("whole_callback: optional=%d one_or_more=%d zero_or_more=%d\n", c.optional,
                c.repeated, c.zero_or_more);
}
