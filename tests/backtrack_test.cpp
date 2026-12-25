// backtrack_test.cpp: tests of the backtracker (src/backtrack.cpp).
//
// Correctness on the shared case table, termination on empty loops, and the blow-up itself:
// the exponential growth is a feature here, so it is tested like one.
#include <gtest/gtest.h>

#include <string>

#include "kleene/regex.h"
#include "match_cases.h"

#ifdef KLEENE_HAVE_RE2
#include "re2_reference.h"
#endif

namespace {

using kleene::Regex;
using kleene::debug::backtrack_search;
using kleene::debug::Stats;

constexpr uint64_t kLimit = 10'000'000;

uint64_t steps(const std::string& pattern, const std::string& text, bool anchored = false) {
    Stats stats;
    backtrack_search(Regex(pattern), text, anchored, &stats, kLimit);
    EXPECT_FALSE(stats.aborted) << pattern;
    return stats.steps;
}

std::string repeat(const std::string& s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += s;
    return out;
}

TEST(Backtracker, CaseTable) {
    for (const MatchCase& c : match_cases()) {
        SCOPED_TRACE("pattern: " + c.pattern + "  text: " + testing::PrintToString(c.text));
        Stats stats;
        const auto match = backtrack_search(Regex(c.pattern), c.text, false, &stats, kLimit);
        EXPECT_FALSE(stats.aborted);
        EXPECT_EQ(to_spans(match), c.spans);
    }
}

#ifdef KLEENE_HAVE_RE2
TEST(MatchCases, TableAgreesWithRe2) {
    for (const MatchCase& c : match_cases()) {
        SCOPED_TRACE("pattern: " + c.pattern + "  text: " + testing::PrintToString(c.text));
        EXPECT_EQ(to_spans(re2_search(*make_re2(c.pattern), c.text)), c.spans);
    }
}
#endif

TEST(Backtracker, AnchoredModeMatchesTheWholeText) {
    const auto full = [](const std::string& pattern, const std::string& text) {
        return to_spans(backtrack_search(Regex(pattern), text, true, nullptr, kLimit));
    };
    EXPECT_EQ(full("a|ab", "ab"), "0-2");  // a plain search would stop at "a"
    EXPECT_EQ(full("a|ab", "abc"), "");
    EXPECT_EQ(full("a*?", "aaa"), "0-3");
    EXPECT_EQ(full("b", "ab"), "");
    EXPECT_EQ(full("", ""), "0-0");
}

TEST(Backtracker, EmptyLoopsTerminateWithoutTheStepLimit) {
    for (const std::string pattern : {"(a*)*", "(|)*", "((a|))*", "(a?)*", "(?:(?:)*)*", "(^)*"}) {
        for (const std::string text : {"", "a", "aaa", "b"}) {
            EXPECT_LT(steps(pattern, text), 1000u) << pattern << " on '" << text << "'";
        }
    }
}

TEST(Backtracker, StepLimitAborts) {
    Stats stats;
    const auto match =
        backtrack_search(Regex("(a+)+b"), std::string(40, 'a'), false, &stats, 100'000);
    EXPECT_FALSE(match);
    EXPECT_TRUE(stats.aborted);
}

TEST(Backtracker, ClassicPatternGrowsExponentially) {
    // (a?){n}a{n} on n a's: each a? must give its byte back, and all 2^n choices are tried.
    const auto cost = [](int n) {
        const std::string count = "{" + std::to_string(n) + "}";
        return steps("(a?)" + count + "a" + count, repeat("a", n));
    };
    EXPECT_GT(cost(16), 50 * cost(8));
}

// The step counts quoted in the docs. They are deterministic, so any change is a real change.
TEST(Backtracker, DocumentedStepCounts) {
    EXPECT_EQ(steps("(a?){4}a{4}", repeat("a", 4)), 125u);
    EXPECT_EQ(steps("(a?){8}a{8}", repeat("a", 8)), 2557u);
    EXPECT_EQ(steps("(a?){12}a{12}", repeat("a", 12)), 49149u);
    EXPECT_EQ(steps("(a?){16}a{16}", repeat("a", 16)), 917501u);
    // The Cloudflare postmortem's examples. Its counts (Perl's debugger): 23, 555, 4067, 5353.
    EXPECT_EQ(steps(".*.*=.*", "x=x"), 40u);
    EXPECT_EQ(steps(".*.*=.*", "x=" + repeat("x", 20)), 1123u);
    EXPECT_EQ(steps(".*.*=.*", repeat("x", 20)), 7546u);
    EXPECT_EQ(steps(".*.*=.*;", "x=" + repeat("x", 20)), 10001u);
}

TEST(Backtracker, CloudflareCoreGrowsFasterThanLinearly) {
    const auto cost = [](int n) { return steps(".*(?:.*=.*)", "x=" + repeat("x", n)); };
    EXPECT_GT(cost(200), 3 * cost(100));  // linear growth would double, quadratic quadruples
    // Without the '=' there is no match, and every start position fails: about cubic.
    const auto failing = [](int n) { return steps(".*(?:.*=.*)", repeat("x", n)); };
    EXPECT_GT(failing(80), 6 * failing(40));
}

}  // namespace
