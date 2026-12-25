// dfa_test.cpp: tests of the lazy DFA (src/dfa.cpp).
#include "dfa.h"

#include <gtest/gtest.h>

#include <string>

#include "kleene/regex.h"
#include "match_cases.h"

namespace {

using kleene::Engine;
using kleene::Regex;
using kleene::debug::dfa_is_match;
using kleene::debug::Stats;

TEST(LazyDFA, CaseTable) {
    for (const MatchCase& c : match_cases()) {
        SCOPED_TRACE("pattern: " + c.pattern + "  text: " + testing::PrintToString(c.text));
        const Regex regex(c.pattern);
        EXPECT_EQ(regex.is_match(c.text, Engine::DFA), !c.spans.empty());
        EXPECT_EQ(regex.is_match(c.text, Engine::DFA), !c.spans.empty()) << "with a warm cache";
        EXPECT_EQ(dfa_is_match(regex, c.text, 0, nullptr), !c.spans.empty()) << "with no cache";
    }
}

TEST(LazyDFA, Anchors) {
    const auto matches = [](const std::string& pattern, const std::string& text) {
        return Regex(pattern).is_match(text, Engine::DFA);
    };
    EXPECT_TRUE(matches("^$", ""));
    EXPECT_FALSE(matches("^$", "a"));
    EXPECT_TRUE(matches("b$", "ab"));
    EXPECT_FALSE(matches("a$", "ab"));
    EXPECT_FALSE(matches("a$b", "ab"));
    EXPECT_FALSE(matches("a^b", "ab"));
    EXPECT_TRUE(matches("(?:a$)?b", "ab"));
}

TEST(LazyDFA, EndThenBeginNeedsBothAtOnce) {
    // The two start states of "$^" contain the same pcs but give different answers. One Regex,
    // both orders: a cache that confused them would give the first answer twice.
    const Regex regex("$^");
    EXPECT_TRUE(regex.is_match("", Engine::DFA));
    EXPECT_FALSE(regex.is_match("a", Engine::DFA));
    EXPECT_TRUE(regex.is_match("", Engine::DFA));
    EXPECT_EQ(regex.count_all("a"), 0u);
}

TEST(LazyDFA, StartsAfterPositionZeroDontPassBegin) {
    EXPECT_EQ(Regex("^a").count_all("aaa"), 1u);
    EXPECT_EQ(Regex("(?:^|b)a").count_all("aaba"), 2u);
}

TEST(LazyDFA, TellsThePikeVMWhereToStart) {
    // If this position were too late, the match would begin too late. In "a*b" a running match
    // has the same pcs as a new one, so comparing sets of pcs alone would get it wrong.
    const auto begin = [](const std::string& pattern, const std::string& text) {
        return Regex(pattern).search(text)->whole.begin;
    };
    EXPECT_EQ(begin("a*b", "ccaaab"), 2u);
    EXPECT_EQ(begin("[ab]*c", "xababc"), 1u);
    EXPECT_EQ(begin("ab|bcd", "xabxbcd"), 1u);
    EXPECT_EQ(begin("aab|b", "aaab"), 1u);
}

TEST(LazyDFA, WordBoundariesDependOnBothNeighbours) {
    // The start state depends on the byte before the start: count_all resumes in mid-text.
    EXPECT_EQ(Regex("\\ba").count_all("aaa a"), 2u);
    EXPECT_EQ(Regex("\\Ba").count_all("aaa a"), 2u);
    // One Regex and both orders, so that a state remembered from one text serves the other.
    const Regex regex("a\\b");
    for (int round = 0; round < 2; ++round) {
        EXPECT_TRUE(regex.is_match("a ", Engine::DFA));
        EXPECT_FALSE(regex.is_match("ab", Engine::DFA));
        EXPECT_TRUE(regex.is_match("a", Engine::DFA));
    }
}

TEST(LazyDFA, SkipsToTheLiteralPrefix) {
    const Regex regex("ab(c|d)+");
    EXPECT_EQ(regex.search("a ab abb abcd")->whole.begin, 9u);
    EXPECT_EQ(regex.search("aababc")->whole.begin, 3u);
    EXPECT_FALSE(regex.is_match("a ab abb ab"));
    EXPECT_EQ(regex.count_all("abcabdabxabc"), 3u);
}

// Which of the last 9 letters were an 'a'? That takes about 2^9 states.
const std::string kManyStates = "a[ab]{8}c";

std::string pseudo_random_ab(size_t n) {
    std::string text;
    uint32_t x = 1;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245 + 12345;
        text += (x >> 16) % 2 ? 'a' : 'b';
    }
    return text;
}

TEST(LazyDFA, ClearsTheCacheWhenItIsFull) {
    const Regex regex(kManyStates);
    const std::string text = pseudo_random_ab(20'000);
    Stats roomy;
    EXPECT_FALSE(dfa_is_match(regex, text, kleene::kDefaultDfaBudget, &roomy));
    EXPECT_EQ(roomy.dfa_cache_clears, 0u);

    // Enough for about half of the states: it clears now and then, but it's worth going on.
    Stats tight;
    EXPECT_TRUE(dfa_is_match(regex, text + "aaaaaaaaac", 40'000, &tight));
    EXPECT_GT(tight.dfa_cache_clears, 0u);
}

TEST(LazyDFA, FallsBackToThePikeVM) {
    const Regex regex(kManyStates);
    for (const bool match : {false, true}) {
        Stats stats;
        const std::string text = pseudo_random_ab(5'000) + (match ? "aaaaaaaaac" : "");
        EXPECT_EQ(dfa_is_match(regex, text, 0, &stats), match);
        EXPECT_TRUE(stats.dfa_fell_back_to_pike);
        EXPECT_EQ(stats.dfa_cache_clears, 5u);
    }
}

}  // namespace
