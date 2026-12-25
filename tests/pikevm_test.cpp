// pikevm_test.cpp: tests of the Pike VM (src/pikevm.cpp) and the sparse set.
#include <gtest/gtest.h>

#include <string>

#include "kleene/regex.h"
#include "match_cases.h"
#include "sparse_set.h"

namespace {

using kleene::Regex;
using kleene::debug::pike_search;
using kleene::debug::Stats;

TEST(SparseSet, InsertContainsClear) {
    kleene::SparseSet set(10);
    EXPECT_FALSE(set.contains(0));
    EXPECT_TRUE(set.insert(7));
    EXPECT_TRUE(set.insert(0));
    EXPECT_FALSE(set.insert(7));
    EXPECT_TRUE(set.contains(7));
    EXPECT_FALSE(set.contains(3));
    EXPECT_EQ(set.size(), 2u);
    set.clear();
    EXPECT_FALSE(set.contains(7));  // stale data is still in the arrays, but doesn't count
    EXPECT_TRUE(set.insert(7));
}

TEST(PikeVM, CaseTable) {
    for (const MatchCase& c : match_cases()) {
        SCOPED_TRACE("pattern: " + c.pattern + "  text: " + testing::PrintToString(c.text));
        EXPECT_EQ(to_spans(pike_search(Regex(c.pattern), c.text, nullptr)), c.spans);
    }
}

TEST(PikeVM, EmptyLoopsTerminate) {
    for (const std::string pattern : {"(a*)*", "(|)*", "((a|))*", "(a?)*", "(?:(?:)*)*", "(^)*"}) {
        const Regex regex(pattern);
        for (const std::string text : {"", "a", "aaa"}) {
            Stats stats;
            EXPECT_TRUE(pike_search(regex, text, &stats)) << pattern << " on '" << text << "'";
            EXPECT_LT(stats.steps, 200u);
        }
    }
}

TEST(PikeVM, ALaterStartNeverBeatsAnEarlierOne) {
    // "b" at 1 finishes long before "abbbbc" at 0, but the match that starts first must win.
    EXPECT_EQ(to_spans(pike_search(Regex("ab*c|b"), "abbbbc", nullptr)), "0-6");
    // If the earlier start fails in the end, the later match counts after all.
    EXPECT_EQ(to_spans(pike_search(Regex("ab*c|b"), "abbbbd", nullptr)), "1-2");
}

// The step counts quoted in docs/05-pikevm.md.
TEST(PikeVM, DocumentedStepCounts) {
    const auto steps = [](const std::string& pattern, const std::string& text) {
        Stats stats;
        pike_search(Regex(pattern), text, &stats);
        return stats.steps;
    };
    EXPECT_EQ(steps("(a?){8}a{8}", std::string(8, 'a')), 452u);
    EXPECT_EQ(steps("(a?){16}a{16}", std::string(16, 'a')), 1668u);
}

}  // namespace
