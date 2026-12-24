// Copyright Jump Trading LLC
// -std=c++26 -flifetime-checking -Rlifetime-contract
// Define BAD_DEPENDENCY only with -fsyntax-only.

struct [[clang::depends_on(value, limit)]] Counter {
    [[clang::points_into(value)]] int* current;
    [[clang::points_into(limit)]] const int* maximum;

    Counter(int& n, const int& max) : current(&n), maximum(&max) {}

    int& get() const { return *current; }
    bool full() const { return *current == *maximum; }
};

int main() {
    int n = 1;
    Counter c(n, 10); // The temporary 10 dies here.
    ++c.get();        // Only needs n.
    return n != 2;
}

#ifdef BAD_DEPENDENCY
bool expired_limit() {
    int n = 1;
    Counter c(n, 10); // expected-note {{dependency invalidated here}}
    ++c.get();
    return c.full(); // expected-error {{use of invalidated dependency 'limit'}}
}
#endif
