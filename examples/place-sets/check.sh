set -euo pipefail
# Copyright Jump Trading LLC
# Run with bash after building clang, count and libc++.
cd "$(dirname "$0")/../.."
export LC_ALL=C
mkdir -p "$HOME/tmp"
d=$(mktemp -d "$HOME/tmp/place-programs.XXXXXXXX")
trap 'rm -rf -- "$d"' EXIT
cxx=(build/bin/clang++ -std=c++26 -stdlib=libc++ -flifetime-checking -Wall -Wextra -Werror)
for tool in count uniq split borrowed lazy table checked-table owners dependencies ranges map; do
    "${cxx[@]}" "examples/place-sets/$tool.cpp" \
        -Wl,-rpath,"$PWD/build/lib/$(build/bin/clang++ -dumpmachine)" -o "$d/$tool"
done

"$d/split"
"$d/borrowed"
"$d/lazy"
"$d/table"
"$d/checked-table"
"$d/owners"
"$d/dependencies"
"$d/ranges"
"$d/map"
# The vector interface sketch has declarations for the trusted primitives.
"${cxx[@]}" -fsyntax-only -Xclang -verify -DBAD_VECTOR examples/place-sets/vector.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_DEPENDENCY examples/place-sets/dependencies.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_OWNER examples/place-sets/owners.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_INVARIANT examples/place-sets/checked-table.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_MOVE examples/place-sets/table.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_LAZY examples/place-sets/lazy.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_MAP examples/place-sets/map.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_RANGES examples/place-sets/ranges.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_SPLIT examples/place-sets/split.cpp
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -DBAD_BORROW examples/place-sets/borrowed.cpp

compare() {
    local n
    n=$(wc -l < "$d/input")
    build/bin/count "$n" < "$d/input"
    "$d/count" "$n" < "$d/input"
    uniq -c < "$d/input" > "$d/expected"
    "$d/uniq" < "$d/input" > "$d/actual"
    cmp "$d/expected" "$d/actual"
}

: > "$d/input"
compare
printf 'one\none\non\n\n\none\na\0b\na\0b\n\377\nlast' > "$d/input"
compare
for n in 4095 4096 4097 65536; do
    head -c "$n" /dev/zero | tr '\0' x > "$d/input"
    compare
    printf '\nend\n' >> "$d/input"
    compare
done
for tool in build/bin/count "$d/count"; do
    status=0
    "$tool" 123 < "$d/input" 2> "$d/error" || status=$?
    test "$status" = 1
    grep -q 'Expected 123 lines, got 2.' "$d/error"
    status=0
    "$tool" 12x < "$d/input" 2> "$d/error" || status=$?
    test "$status" = 2
done

# The same operations in the wrong order must fail even with warnings off.
"${cxx[@]}" -w -fsyntax-only -Xclang -verify -Iexamples/place-sets -x c++ - <<'EOF'
#include "uniq.cpp"
void misplaced_replacement() {
    Line prev{1}, line{2};
    auto first = prev.cbegin(), last = prev.cend();
    replace(prev, line); // expected-note {{dependency invalidated here}}
    print_run(first, last, 1); // expected-error {{use of invalidated dependency}}
}
void mixed_endpoints() {
    Line prev{1}, line{2};
    print_run(prev.cbegin(), line.cend(), 1); // expected-error {{cannot prove arguments belong to the same sequence}}
}
EOF
printf 'count, uniq -c, eager and lazy split, borrowed ranges, tables, owners, named dependencies, range construction, maps and lifetime diagnostics passed\n'
