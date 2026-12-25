// many_states.cpp: patterns that need more and more DFA states, on 3 MB of random a's and b's.
//
// Usage: many_states > bench/results/many_states.csv
//
// a[ab]{n}c has to remember which of the last n + 1 letters were an 'a', so it needs about
// 2^(n+1) states. This shows when the cache overflows, and what that costs.
#include <chrono>
#include <iostream>
#include <string>

#include "dfa.h"
#include "kleene/regex.h"

int main() {
    std::string text;
    uint32_t x = 1;
    for (int i = 0; i < 3'000'000; ++i) {
        x = x * 1103515245 + 12345;
        text += (x >> 16) % 2 ? 'a' : 'b';
    }
    std::cout << "n,ms,cache_clears,fell_back_to_pike\n";
    for (const int n : {8, 10, 12, 14}) {
        const kleene::Regex regex("a[ab]{" + std::to_string(n) + "}c");
        kleene::debug::Stats stats;
        const auto start = std::chrono::steady_clock::now();
        kleene::debug::dfa_is_match(regex, text, kleene::kDefaultDfaBudget, &stats);
        const std::chrono::duration<double, std::milli> ms =
            std::chrono::steady_clock::now() - start;
        std::cout << n << ',' << ms.count() << ',' << stats.dfa_cache_clears << ','
                  << stats.dfa_fell_back_to_pike << '\n';
    }
}
