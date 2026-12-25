// api_test.cpp: tests of the public API in include/kleene/regex.h.
#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "dfa.h"
#include "kleene/regex.h"

namespace {

using kleene::Engine;
using kleene::Regex;
using kleene::Span;

std::vector<Span> spans(const std::string& pattern, const std::string& text) {
    std::vector<Span> out;
    const Regex regex(pattern);
    for (const kleene::Match& match : regex.find_all(text)) out.push_back(match.whole);
    EXPECT_EQ(regex.count_all(text), out.size());
    return out;
}

TEST(SyntaxError, CarriesMessageAndPosition) {
    const kleene::SyntaxError error("bad thing", 7);
    EXPECT_STREQ(error.what(), "bad thing");
    EXPECT_EQ(error.pos, 7u);
    EXPECT_THROW(Regex("a("), kleene::SyntaxError);
}

TEST(Regex, SearchReturnsCaptures) {
    const Regex regex("(\\w+)@(\\w+)(\\.com)?");
    EXPECT_EQ(regex.num_groups(), 3u);
    const auto match = regex.search("mail bob@site now");
    ASSERT_TRUE(match);
    EXPECT_EQ(match->whole, (Span{5, 13}));
    ASSERT_EQ(match->groups.size(), 4u);
    EXPECT_EQ(match->groups[0], match->whole);
    EXPECT_EQ(match->groups[1], (Span{5, 8}));
    EXPECT_EQ(match->groups[2], (Span{9, 13}));
    EXPECT_EQ(match->groups[3], std::nullopt);
    EXPECT_FALSE(regex.search("nothing here"));
}

TEST(Regex, IsMatch) {
    for (const Engine engine : {Engine::Auto, Engine::PikeVM, Engine::DFA, Engine::Backtrack}) {
        EXPECT_TRUE(Regex("b+").is_match("abbc", engine));
        EXPECT_FALSE(Regex("b+$").is_match("abbc", engine));
    }
}

TEST(Regex, FullMatch) {
    EXPECT_TRUE(Regex("a|ab").full_match("ab"));  // not the same as searching first
    EXPECT_FALSE(Regex("a|ab").full_match("abc"));
    EXPECT_FALSE(Regex("b").full_match("ab"));
    EXPECT_TRUE(Regex("(a*)*").full_match(""));
    EXPECT_TRUE(Regex("^a$").full_match("a"));
    EXPECT_TRUE(Regex("a*?").full_match("aaa"));
}

TEST(Regex, FindAll) {
    using Spans = std::vector<Span>;
    EXPECT_EQ(spans("ab", "abxabab"), (Spans{{0, 2}, {3, 5}, {5, 7}}));
    EXPECT_EQ(spans("a", "bbb"), Spans{});
    EXPECT_EQ(spans("", "ab"), (Spans{{0, 0}, {1, 1}, {2, 2}}));
    // An empty match directly after another match is skipped, as in RE2's GlobalReplace.
    EXPECT_EQ(spans("a*", "a"), (Spans{{0, 1}}));
    EXPECT_EQ(spans("a*", "baac"), (Spans{{0, 0}, {1, 3}, {4, 4}}));
    EXPECT_EQ(spans("a*?", "aa"), (Spans{{0, 0}, {1, 1}, {2, 2}}));
    // Anchors refer to the whole text, not to where the search resumed.
    EXPECT_EQ(spans("^a", "aaa"), (Spans{{0, 1}}));
    EXPECT_EQ(spans("a$", "aaa"), (Spans{{2, 3}}));
    EXPECT_EQ(spans("^a|b", "aab"), (Spans{{0, 1}, {2, 3}}));
}

TEST(Regex, BacktrackEngineThrowsRatherThanLie) {
    // Reaches the real limit of 10^8 steps. "(a+)+b" would too, but nearly all of its steps are
    // splits, which are slow under the sanitizers. Here nearly all are plain byte comparisons.
    EXPECT_THROW(Regex("a{1000}b").search(std::string(200'000, 'a'), Engine::Backtrack),
                 kleene::StepLimitExceeded);
}

TEST(Regex, DfaCannotSearch) {
    EXPECT_THROW(Regex("a").search("a", Engine::DFA), std::invalid_argument);
}

// Regex itself has to notice that the DFA gave up, and ask the Pike VM instead. Taking "gave up"
// for "no match" would be silent and wrong.
TEST(Regex, FallsBackWhenTheDfaGivesUp) {
    // a[ab]{20}c on random letters needs a new state for nearly every byte. The other branch
    // never matches. Its many different bytes only make each state's row of the table long, so
    // that the normal 8 MB fill up quickly.
    std::string pattern = "a[ab]{20}c|";
    for (int byte = 0x80; byte <= 0xff; ++byte) pattern += static_cast<char>(byte);
    std::string text;
    uint32_t x = 1;
    for (int i = 0; i < 95'000; ++i) {
        x = x * 1103515245 + 12345;
        text += (x >> 16) % 2 ? 'a' : 'b';
    }
    const std::string with_match = text + std::string(21, 'a') + "c";
    const Span expected{text.size(), with_match.size()};

    // Make sure that this text really does it, or the rest would test nothing.
    kleene::debug::Stats stats;
    const Regex regex(pattern);
    EXPECT_FALSE(kleene::debug::dfa_is_match(regex, text, kleene::kDefaultDfaBudget, &stats));
    ASSERT_TRUE(stats.dfa_fell_back_to_pike);

    EXPECT_FALSE(regex.is_match(text));
    const auto match = regex.search(with_match);
    ASSERT_TRUE(match);
    EXPECT_EQ(match->whole, expected);
}

TEST(Regex, ThreadsCanShareOne) {
    const Regex regex("(a|b)*c\\d");
    std::vector<std::thread> threads;
    std::atomic<int> wrong = 0;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 200; ++i) {
                const std::string text(static_cast<size_t>(i % 50), t % 2 ? 'a' : 'b');
                if (regex.is_match(text) || !regex.is_match(text + "c7")) ++wrong;
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    EXPECT_EQ(wrong, 0);
}

TEST(Regex, MoreThreadsThanWorkspaces) {
    // There are 32 workspaces. The others have to wait, and still get the right answers.
    const Regex regex("(\\w+)@(\\w+)");
    std::vector<std::thread> threads;
    std::atomic<int> wrong = 0;
    for (int t = 0; t < 40; ++t) {
        threads.emplace_back([&, t] {
            const std::string name(static_cast<size_t>(1 + t % 7), 'x');
            const std::string text = "to " + name + "@site, " + name + "@home";
            for (int i = 0; i < 50; ++i) {
                const auto match = regex.search(text);
                if (!match || match->groups[1] != Span{3, 3 + name.size()}) ++wrong;
                if (regex.count_all(text) != 2 || regex.full_match(text)) ++wrong;
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    EXPECT_EQ(wrong, 0);
}

TEST(Regex, CopiesShareTheCompiledPattern) {
    const Regex original("a+");
    const Regex copy = original;
    EXPECT_TRUE(copy.is_match("caat"));
}

}  // namespace
