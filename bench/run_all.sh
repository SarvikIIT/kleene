#!/usr/bin/env bash
# run_all.sh: repeats every benchmark and redraws the plots.
#
# Usage: bench/run_all.sh        (from anywhere, after building the release preset)
#
# The parts run one after the other, on one core (bench_threads: on eight), because benchmarks
# that run at the same time would slow each other down. Close other programs first.
set -eu
cd "$(dirname "$0")/.."
corpus=bench/corpus/access.log
[ -f $corpus ] || python3 bench/corpus/gen_logs.py > $corpus

./build/release/steps > bench/results/steps.csv
bench/run_isolated.sh build/release > bench/results/pathological.csv
bench/run_isolated.sh build/release count_all > bench/results/count_all_after.csv
{
    bench/environment.sh
    echo "# corpus: bench/corpus/gen_logs.py, 50 MB"
    taskset -c 2 ./build/release/bench $corpus --benchmark_format=csv
} > bench/results/normal.csv
{
    bench/environment.sh
    taskset -c 2 ./build/release/bench_captures $corpus
} > bench/results/captures_after.csv
{
    bench/environment.sh
    echo "# one thread per core: 8 performance cores, second hardware threads unused"
    taskset -c 0,2,4,6,8,10,12,14 ./build/release/bench_threads $corpus
} > bench/results/threads_after.csv
{
    bench/environment.sh
    echo "# first 10 MB of the log; median of 11 rounds in which the methods take turns"
    taskset -c 2 ./build/release/bench_find_all $corpus
} > bench/results/find_all_methods.csv
python3 bench/plot.py
