// bench_normal.cpp: throughput on ordinary patterns, over a synthetic web server log.
//
// Usage: bench CORPUS [Google Benchmark options]
//
// Two measurements per pattern and library, both in bytes per second:
//   lines:  for each line, does it match? (what grep does)
//   count:  how many matches are there in the whole text?
// Every run's result is compared with RE2's. If the libraries don't agree on the answer, they
// weren't doing the same work, and the program stops instead of printing a number.
#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "adapters/engine.h"
#include "workloads.h"

void register_compile_benchmarks();  // bench_compile.cpp

namespace {

std::string corpus;
std::vector<std::string_view> lines;

size_t matching_lines(RegexEngine& engine) {
    size_t count = 0;
    for (const std::string_view line : lines) count += engine.is_match(line);
    return count;
}

void run(benchmark::State& state, const Workload& workload, const std::string& name, bool by_line,
         size_t expected) {
    const auto engine = make_engine(name, workload.pattern);
    for (auto _ : state) {
        const size_t count = by_line ? matching_lines(*engine) : engine->count_all(corpus);
        if (count != expected) {
            std::cerr << "WRONG RESULT: " << workload.name << " with " << name << ": " << count
                      << ", but RE2 says " << expected << '\n';
            std::exit(1);
        }
    }
    state.SetBytesProcessed(static_cast<int64_t>(corpus.size()) * state.iterations());
    state.counters["matches"] = static_cast<double>(expected);
}

void register_throughput_benchmarks() {
    for (const Workload& workload : workloads()) {
        const auto reference = make_engine("re2", workload.pattern);
        const size_t by_line = matching_lines(*reference), total = reference->count_all(corpus);
        for (const std::string& engine : normal_engines()) {
            for (const bool lines_mode : {true, false}) {
                const size_t expected = lines_mode ? by_line : total;
                benchmark::RegisterBenchmark(
                    (lines_mode ? "lines/" : "count/") + workload.name + "/" + engine,
                    [&workload, &engine, lines_mode, expected](benchmark::State& state) {
                        run(state, workload, engine, lines_mode, expected);
                    })
                    ->Iterations(1)  // one pass over the corpus is long enough to time
                    ->Repetitions(10)
                    ->Unit(benchmark::kMillisecond);
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    benchmark::Initialize(&argc, argv);
    if (argc != 2) {
        std::cerr << "usage: bench CORPUS [--benchmark_...]\n"
                     "Create the corpus with bench/corpus/gen_logs.py.\n";
        return 2;
    }
    std::ifstream file(argv[1], std::ios::binary);
    std::stringstream buffer;
    buffer << file.rdbuf();
    corpus = buffer.str();
    if (corpus.empty()) {
        std::cerr << "bench: can't read " << argv[1] << '\n';
        return 2;
    }
    for (size_t pos = 0; pos < corpus.size();) {
        const size_t end = std::min(corpus.find('\n', pos), corpus.size());
        lines.push_back(std::string_view(corpus).substr(pos, end - pos));
        pos = end + 1;
    }
    register_throughput_benchmarks();
    register_compile_benchmarks();
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
}
