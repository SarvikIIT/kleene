#!/usr/bin/env bash
# run_isolated.sh: runs all hard cases, each in its own process with a 5 second limit.
#
# Usage: bench/run_isolated.sh BUILD_DIR > bench/results/pathological.csv
#        bench/run_isolated.sh BUILD_DIR count_all > bench/results/count_all_after.csv
#
# A timeout, a crash or a library's own limit is a result, not an error, and is recorded as one.
# After two timeouts in a row, larger inputs for that engine are not tried: the CSV has no row
# for them, and nothing is assumed about them.
set -u
ulimit -v $((8 * 1024 * 1024))  # 8 GB, so that no library can exhaust the machine's memory
runner="$1/pathological_runner"
"$(dirname "$0")/environment.sh"
echo "workload,engine,n,outcome,detail,ns"

engines=(std::regex pcre2 pcre2-raised pcre2-jit pcre2-jit-raised re2 kleene kleene-pike kleene-backtrack)

run_case() {
    local output code
    output=$(taskset -c 2 timeout --signal=KILL 5 "$runner" "$1" "$2" "$3" 2>/dev/null)
    code=$?
    case $code in
        0) echo "$1,$2,$3,ok,,$output" ;;
        3) echo "$1,$2,$3,limit-hit,$output," ;;
        5) echo "$1,$2,$3,cannot-compile,$(echo "$output" | tr , ';'),"; return 2 ;;
        124 | 137) echo "$1,$2,$3,timeout,5 s,"; return 1 ;;
        *) if [ $code -gt 128 ]; then echo "$1,$2,$3,crash,SIG$(kill -l $((code - 128))),"
           else echo "$1,$2,$3,error,exit code $code,"; fi ;;
    esac
    return 0
}

for workload in ${2:-exponential cloudflare_core cloudflare_full cloudflare_nomatch}; do
    case $workload in
        exponential) sizes=$(seq 5 30) ;;
        count_all) sizes="1000 10000 100000 1000000 10000000" ;;
        *) sizes="10 100 1000 10000 100000" ;;
    esac
    for engine in "${engines[@]}"; do
        # These two are only there to compare single searches.
        [[ $workload = count_all && $engine =~ ^kleene- ]] && continue
        timeouts=0
        for n in $sizes; do
            run_case $workload "$engine" "$n"
            case $? in
                0) timeouts=0 ;;
                1) timeouts=$((timeouts + 1)) ;;
                2) [ $workload = exponential ] || break ;;  # the pattern doesn't depend on n
            esac
            [ $timeouts -eq 2 ] && break
        done
    done
done
