// bench_threads.cpp: what happens when several threads use one compiled pattern?
//
// Usage: bench_threads CORPUS > bench/results/threads_after.csv
//
// Every thread does the same amount of work, so perfect scaling means that the total number of
// calls per second grows with the number of threads. "kleene, one each" is the reference: there
// every thread has a Regex of its own, and nothing is shared.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "adapters/engine.h"
#include "kleene/regex.h"

namespace {

constexpr size_t kLines = 1000;
constexpr int kPassesPerThread = 100;
constexpr int kRounds = 7;

// Every thread gets its own searcher from this. What the searchers share is up to the caller.
using Search = std::function<size_t(const std::string&)>;
using MakeSearch = std::function<Search()>;

// Runs the threads, and returns millions of calls per second for all of them together.
double measure(int num_threads, const MakeSearch& make_search,
               const std::vector<std::string>& lines, size_t expected) {
    std::atomic<int> ready = 0;
    std::atomic<bool> go = false, wrong = false;
    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&] {
            const Search search = make_search();
            for (const std::string& line : lines) search(line);  // fill the caches first
            ++ready;
            while (!go) std::this_thread::yield();
            for (int pass = 0; pass < kPassesPerThread; ++pass) {
                size_t sum = 0;
                for (const std::string& line : lines) sum += search(line);
                if (sum != expected) wrong = true;
            }
        });
    }
    while (ready < num_threads) std::this_thread::yield();
    const auto start = std::chrono::steady_clock::now();
    go = true;
    for (std::thread& thread : threads) thread.join();
    const std::chrono::duration<double, std::micro> time = std::chrono::steady_clock::now() - start;
    if (wrong) {
        std::cerr << "WRONG RESULT\n";
        std::exit(1);
    }
    return static_cast<double>(num_threads) * kPassesPerThread * kLines / time.count();
}

// is_match only needs the DFA. The captures need the Pike VM as well.
Search kleene_search(std::shared_ptr<const kleene::Regex> regex, bool captures) {
    if (!captures) return [regex](const std::string& line) { return regex->is_match(line); };
    return [regex](const std::string& line) {
        const auto match = regex->search(line);
        return match ? match->groups.back()->end : 0;
    };
}

}  // namespace

int main(int argc, char** argv) {
    std::ifstream file(argc == 2 ? argv[1] : "");
    std::vector<std::string> lines;
    for (std::string line; lines.size() < kLines && std::getline(file, line);) {
        lines.push_back(line);
    }
    if (lines.size() < kLines) {
        std::cerr << "usage: bench_threads CORPUS (see bench/corpus/gen_logs.py)\n";
        return 2;
    }

    std::cout << "call,who,threads,million_calls_per_s\n";
    for (const bool captures : {false, true}) {
        const std::string pattern = captures ? R"((\d{2})/(\w{3})/(\d{4}))" : "[a-z]+ing";
        const auto shared = std::make_shared<const kleene::Regex>(pattern);
        size_t expected = 0;
        for (const std::string& line : lines) expected += kleene_search(shared, captures)(line);

        const std::vector<std::pair<std::string, MakeSearch>> contenders = {
            {"kleene shared", [&] { return kleene_search(shared, captures); }},
            {"kleene one each",
             [&] { return kleene_search(std::make_shared<kleene::Regex>(pattern), captures); }},
        };
        for (const int num_threads : {1, 2, 4, 8}) {
            std::vector<std::vector<double>> results(contenders.size());
            for (int round = 0; round < kRounds; ++round) {
                for (size_t i = 0; i < contenders.size(); ++i) {
                    results[i].push_back(
                        measure(num_threads, contenders[i].second, lines, expected));
                }
            }
            for (size_t i = 0; i < contenders.size(); ++i) {
                std::ranges::sort(results[i]);
                std::cout << (captures ? "search" : "is_match") << ',' << contenders[i].first << ','
                          << num_threads << ',' << results[i][kRounds / 2] << '\n';
            }
        }
    }
}
