// workloads.h: the patterns for the normal workloads, shared by both Google Benchmark files.
#pragma once

#include <string>
#include <vector>

struct Workload {
    std::string name, pattern;
};

inline const std::vector<Workload>& workloads() {
    static const std::vector<Workload> all = {
        {"literal", "Mozilla"},
        {"ipv4", "\\d+\\.\\d+\\.\\d+\\.\\d+"},
        {"api_call", "(GET|POST|PUT|DELETE) /api/\\w+"},
        {"ten_words", "error|timeout|login|logout|search|checkout|payment|admin|upload|download"},
        {"ing_words", "[a-z]+ing"},
        {"status_5xx", " 5\\d\\d "},
        {"date", "\\d{2}/\\w{3}/\\d{4}"},
    };
    return all;
}

// The engines that take part in the normal benchmarks.
inline const std::vector<std::string>& normal_engines() {
    static const std::vector<std::string> names = {"std::regex", "pcre2", "pcre2-jit", "re2",
                                                   "kleene"};
    return names;
}
