// linear_time_test.cpp: checks the project's central claim by counting instructions.
//
// Counting steps instead of measuring time makes the tests exact and repeatable.
#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "kleene/regex.h"
#include "program.h"

namespace {

using kleene::Regex;
using kleene::debug::Stats;

struct Cost {
    uint64_t steps, program_size;
};

Cost pike_cost(const std::string& pattern, const std::string& text) {
    const Regex regex(pattern);
    Stats stats;
    kleene::debug::pike_search(regex, text, &stats);
    const std::string dump = regex.dump_program();
    return {stats.steps, static_cast<uint64_t>(std::count(dump.begin(), dump.end(), '\n'))};
}

void expect_within_bound(const std::string& pattern, const std::string& text) {
    const Cost cost = pike_cost(pattern, text);
    EXPECT_LE(cost.steps, 4 * cost.program_size * (text.size() + 1)) << pattern;
}

TEST(LinearTime, StepsAreBoundedByProgramTimesText) {
    for (int n = 5; n <= 30; ++n) {
        const std::string count = "{" + std::to_string(n) + "}";
        expect_within_bound("(a?)" + count + "a" + count, std::string(static_cast<size_t>(n), 'a'));
    }
    for (const size_t n : {10u, 100u, 1000u, 10000u}) {
        expect_within_bound(".*(?:.*=.*)", "x=" + std::string(n, 'x'));
        expect_within_bound(".*(?:.*=.*)", std::string(n, 'x'));
    }
}

TEST(LinearTime, DoublingTheTextDoublesTheSteps) {
    // Only for fixed patterns: the program for (a?){n}a{n} grows with n as well.
    for (const std::string pattern : {".*(?:.*=.*)", "(a|aa)*b", "(a+)+b"}) {
        for (const size_t n : {1000u, 4000u}) {
            const auto once = pike_cost(pattern, std::string(n, 'a')).steps;
            const auto twice = pike_cost(pattern, std::string(2 * n, 'a')).steps;
            EXPECT_LE(static_cast<double>(twice), 2.2 * static_cast<double>(once)) << pattern;
        }
    }
}

TEST(LinearTime, TheBacktrackerExceedsTheSameBound) {
    // Proves that the bound above means something: the same program and text, run depth-first.
    const std::string text(20, 'a');
    Stats stats;
    kleene::debug::backtrack_search(Regex("(a?){20}a{20}"), text, false, &stats, 1'000'000);
    EXPECT_TRUE(stats.aborted);
}

}  // namespace
