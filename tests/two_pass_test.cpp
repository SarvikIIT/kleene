// two_pass_test.cpp: tests of find_all's method for hard cases (src/two_pass.cpp), and of the
// switch to it (for_each_match in src/regex.cpp).
#include "two_pass.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "kleene/regex.h"
#include "match_cases.h"

namespace {

using kleene::Match;
using kleene::Regex;
using kleene::debug::AllMatches;
using kleene::debug::find_all;
using kleene::debug::Stats;

std::string random_letters(size_t n, const std::string& letters) {
    std::string text;
    uint32_t x = 1;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245 + 12345;
        text += letters[(x >> 16) % letters.size()];
    }
    return text;
}

void expect_same(const Regex& regex, const std::string& text) {
    const auto one_by_one = find_all(regex, text, AllMatches::OneByOne, nullptr);
    // Not EXPECT_EQ on the vectors: with a million matches, printing them would take forever.
    EXPECT_TRUE(find_all(regex, text, AllMatches::TwoPasses, nullptr) == one_by_one);
    EXPECT_TRUE(regex.find_all(text) == one_by_one);
    EXPECT_EQ(regex.count_all(text), one_by_one.size());
}

TEST(TwoPass, CaseTable) {
    for (const MatchCase& c : match_cases()) {
        SCOPED_TRACE("pattern: " + c.pattern + "  text: " + testing::PrintToString(c.text));
        const Regex regex(c.pattern);
        const auto all = find_all(regex, c.text, AllMatches::TwoPasses, nullptr);
        EXPECT_EQ(to_spans(all.empty() ? std::nullopt : std::optional(all[0])), c.spans);
        expect_same(regex, c.text);
    }
}

TEST(TwoPass, UndoesCapturesWhenALoopLeadsNowhere) {
    // The walk goes round the outer loop on an empty iteration, comes back to where it was, and
    // has to leave by another branch. What group 1 captured on the detour must be gone.
    for (const std::string pattern : {"(|a)*", "(|a)+b", "(a*)*b", "((a?)*?)*b", "(?:(a)|)*c"}) {
        for (const std::string text : {"", "a", "aab", "aaab b", "aac"}) {
            SCOPED_TRACE(pattern + " on " + text);
            expect_same(Regex(pattern), text);
        }
    }
}

TEST(TwoPass, TextsLongerThanOneWindow) {
    // Windows have at most 65,536 positions, so matches, word boundaries and the end of the text
    // fall on both sides of a border.
    for (const size_t n : {65'535u, 65'536u, 65'537u}) {
        const std::string text = random_letters(n, "aab \n");
        for (const std::string pattern : {"\\ba+\\b", "(a|b)+?$", "^a|\\Bb", "[^a]*"}) {
            SCOPED_TRACE(pattern + " on " + std::to_string(n));
            expect_same(Regex(pattern), text);
        }
    }
    // One match across several windows.
    const std::string text = "<" + std::string(140'000, 'x') + ">";
    EXPECT_TRUE(find_all(Regex("<(x*)>"), text, AllMatches::TwoPasses, nullptr) ==
                find_all(Regex("<(x*)>"), text, AllMatches::OneByOne, nullptr));
}

TEST(TwoPass, ManyBackwardStates) {
    // Read backwards, this pattern has to remember which of the last 20 letters were an 'a', so
    // nearly every position needs a new state. They don't fit in the budget all at once.
    expect_same(Regex("c[ab]{20}a"), random_letters(150'000, "abababababababababababababababc"));
}

TEST(TwoPass, OneRegexManyTexts) {
    // The states are kept from one text to the next, but nothing about the text itself may be.
    const Regex regex("(a+)(b?)");
    for (const std::string text : {"aab", "", "b", "xaaxab", "aab", "^", "aaaaaaaaaaaaaaaaaaaa"}) {
        expect_same(regex, text);
    }
}

// ---- The switch ----

const std::string kHard = "a.*b|a";  // every match has to look for a 'b' as far as the end

TEST(FindAll, OrdinaryPatternsStayWithOneSearchPerMatch) {
    std::string log;
    for (int i = 0; i < 200; ++i) {
        log += "10.0.0." + std::to_string(i) + " - [02/Jul/2019:13:42:00] \"GET /api/users\"\n";
    }
    for (const std::string pattern : {R"(\d+\.\d+\.\d+\.\d+)", "GET|POST", "[a-z]+", ".*", "x*"}) {
        Stats stats;
        find_all(Regex(pattern), log, AllMatches::Auto, &stats);
        EXPECT_FALSE(stats.used_two_passes) << pattern;
    }
}

TEST(FindAll, SwitchesInTheMiddleOfAText) {
    // The first half is harmless. The matches found before the switch must be kept, and an empty
    // match directly after the last of them must still be skipped.
    const std::string text = random_letters(300, "bcd") + std::string(300, 'a');
    for (const std::string pattern : {"a.*b|a", "a.*b|", "(b)|(a).*b|a"}) {
        SCOPED_TRACE(pattern);
        Stats stats;
        const auto all = find_all(Regex(pattern), text, AllMatches::Auto, &stats);
        EXPECT_TRUE(stats.used_two_passes);
        EXPECT_TRUE(all == find_all(Regex(pattern), text, AllMatches::OneByOne, nullptr));
    }
}

TEST(FindAll, WorkIsLinearInTheText) {
    // Counts what is read and executed instead of measuring time.
    const Regex regex(kHard);
    const std::string dump = regex.dump_program();
    const auto program_size = static_cast<uint64_t>(std::count(dump.begin(), dump.end(), '\n'));
    for (const size_t n : {1'000u, 10'000u}) {
        Stats stats;
        EXPECT_EQ(find_all(regex, std::string(n, 'a'), AllMatches::Auto, &stats).size(), n);
        EXPECT_TRUE(stats.used_two_passes);
        // 4 times the text until the switch, up to 3 times in the search that passes the limit,
        // and twice for the backward pass.
        EXPECT_LE(stats.bytes_read, 9 * (n + 1));
        EXPECT_LE(stats.steps, 9 * 4 * program_size * (n + 1));
    }
    // The same bound is far exceeded without the switch, so it means something.
    Stats stats;
    find_all(regex, std::string(1'000, 'a'), AllMatches::OneByOne, &stats);
    EXPECT_GT(stats.bytes_read, 100 * 1'000u);
}

TEST(FindAll, TenMegabytesOfTheHardCase) {
    // With one search per match this would read 10^14 bytes, which takes days.
#ifdef NDEBUG
    const size_t n = 10'000'000;
#else
    const size_t n = 300'000;  // everything is about 50 times slower with the sanitizers
#endif
    EXPECT_EQ(Regex(kHard).count_all(std::string(n, 'a')), n);
}

}  // namespace
