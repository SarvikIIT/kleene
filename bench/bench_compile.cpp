// bench_compile.cpp: how long each library takes to compile the workload patterns.
#include <benchmark/benchmark.h>

#include "adapters/engine.h"
#include "workloads.h"

void register_compile_benchmarks() {
    for (const Workload& workload : workloads()) {
        for (const std::string& engine : normal_engines()) {
            benchmark::RegisterBenchmark("compile/" + workload.name + "/" + engine,
                                         [&workload, &engine](benchmark::State& state) {
                                             for (auto _ : state) {
                                                 auto regex = make_engine(engine, workload.pattern);
                                                 benchmark::DoNotOptimize(regex);
                                             }
                                         })
                ->MinTime(0.02)
                ->Repetitions(10)
                ->Unit(benchmark::kMicrosecond);
        }
    }
}
