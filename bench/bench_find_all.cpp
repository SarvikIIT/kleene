// bench_find_all.cpp: find_all's two methods next to each other, on ordinary patterns.
//
// Usage: bench_find_all CORPUS > bench/results/find_all_methods.csv
//
// The two-pass method is there for hard cases. This shows what it would cost to use it always,
// and that kleene doesn't switch to it when it needn't. The time includes building the result.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "kleene/regex.h"
#include "workloads.h"

int main(int argc, char** argv) {
    using kleene::debug::AllMatches;
    constexpr size_t kBytes = 10'000'000;
    constexpr int kRounds = 11;
    std::ifstream file(argc == 2 ? argv[1] : "", std::ios::binary);
    std::string text(kBytes, '\0');
    if (!file.read(text.data(), kBytes)) {
        std::cerr << "usage: bench_find_all CORPUS (see bench/corpus/gen_logs.py)\n";
        return 2;
    }

    std::cout << "pattern,matches,one_by_one_mb_per_s,two_passes_mb_per_s,auto_mb_per_s,"
                 "auto_switched\n";
    const std::vector<AllMatches> methods = {AllMatches::OneByOne, AllMatches::TwoPasses,
                                             AllMatches::Auto};
    for (const Workload& workload : workloads()) {
        const kleene::Regex regex(workload.pattern);
        std::vector<std::vector<double>> speeds(methods.size());
        kleene::debug::Stats stats;
        size_t matches = 0;
        for (int round = 0; round < kRounds; ++round) {
            for (size_t i = 0; i < methods.size(); ++i) {
                stats = {};
                const auto start = std::chrono::steady_clock::now();
                const size_t count = find_all(regex, text, methods[i], &stats).size();
                const std::chrono::duration<double, std::micro> time =
                    std::chrono::steady_clock::now() - start;
                speeds[i].push_back(kBytes / time.count());
                if (round + i > 0 && count != matches) {
                    std::cerr << "WRONG RESULT: " << workload.name << '\n';
                    return 1;
                }
                matches = count;
            }
        }
        std::cout << workload.name << ',' << matches;
        for (std::vector<double>& speed : speeds) {
            std::ranges::sort(speed);
            std::cout << ',' << speed[kRounds / 2];
        }
        std::cout << ',' << stats.used_two_passes << '\n';
    }
}
