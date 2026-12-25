// bench_captures.cpp: the first match in each log line, with all its capture groups.
//
// Usage: bench_captures CORPUS > bench/results/captures_after.csv
//
// This is what a log parser does, and the case that yes/no and counting leave out. The lines are
// short, so the fixed cost of a call shows: that is why C++ allocations are counted as well.
// (PCRE2 allocates with malloc, which isn't counted, so its field stays empty.)
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "adapters/engine.h"
#include "workloads.h"

static size_t allocations = 0;

void* operator new(size_t size) {
    ++allocations;
    if (void* memory = std::malloc(size)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void operator delete(void* memory, size_t) noexcept {
    std::free(memory);
}

namespace {

const std::vector<Workload> kPatterns = {
    {"ipv4", R"((\d+)\.(\d+)\.(\d+)\.(\d+))"},
    {"date", R"((\d{2})/(\w{3})/(\d{4}))"},
    {"api_call", R"((GET|POST|PUT|DELETE) /api/(\w+))"},
    {"request", R"((GET|POST|PUT|DELETE) (\S+) HTTP/(\d)\.(\d))"},
};
constexpr size_t kLines = 20'000;
constexpr int kRounds = 15;

struct Entry {
    std::string name;
    std::unique_ptr<RegexEngine> engine;
    std::vector<double> ns;  // per line, one value for each round
    double allocations = 0;  // per line, in the last round
};

size_t run(Entry& entry, const std::vector<std::string>& lines) {
    size_t sum = 0;
    const size_t allocations_before = allocations;
    const auto start = std::chrono::steady_clock::now();
    for (const std::string& line : lines) sum += entry.engine->captures(line);
    const std::chrono::duration<double, std::nano> time = std::chrono::steady_clock::now() - start;
    const auto count = static_cast<double>(lines.size());
    entry.allocations = static_cast<double>(allocations - allocations_before) / count;
    entry.ns.push_back(time.count() / count);
    return sum;
}

}  // namespace

int main(int argc, char** argv) {
    std::ifstream file(argc == 2 ? argv[1] : "");
    std::vector<std::string> lines;
    for (std::string line; lines.size() < kLines && std::getline(file, line);) {
        lines.push_back(line);
    }
    if (lines.size() < kLines) {
        std::cerr << "usage: bench_captures CORPUS (see bench/corpus/gen_logs.py)\n";
        return 2;
    }

    std::cout << "pattern,engine,ns_per_line,cpp_allocations_per_line\n";
    for (const Workload& workload : kPatterns) {
        std::vector<Entry> entries;
        for (const std::string& name : normal_engines()) {
            entries.push_back({name, make_engine(name, workload.pattern), {}, 0});
        }
        // The libraries take turns, so that a busy moment on the machine hits all of them.
        for (int round = 0; round < kRounds; ++round) {
            const size_t expected = run(entries[0], lines);
            for (size_t i = 1; i < entries.size(); ++i) {
                if (run(entries[i], lines) == expected) continue;
                std::cerr << "WRONG RESULT: " << workload.name << " with " << entries[i].name
                          << '\n';
                return 1;
            }
        }
        for (Entry& entry : entries) {
            std::ranges::sort(entry.ns);
            std::cout << workload.name << ',' << entry.name << ',' << entry.ns[kRounds / 2] << ',';
            if (!entry.name.starts_with("pcre2")) std::cout << entry.allocations;
            std::cout << '\n';
        }
    }
}
