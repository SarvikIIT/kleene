// compiler_test.cpp: tests of the compiler (src/compiler.cpp).
//
// Mostly golden tests: the exact instruction listing for one pattern per compilation rule.
// Every listing was written by hand from the rules, not copied from the output.
#include "compiler.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "kleene/regex.h"
#include "parser.h"

namespace {

kleene::Program compile(const std::string& pattern) {
    const kleene::ParseResult parsed = kleene::parse(pattern);
    return kleene::compile(parsed.root, parsed.num_groups);
}

// The listing without the frame that every program has ("0: save 0" and "save 1, match"),
// as one line, e.g. "1: byte 'a' | 2: byte 'b'".
std::string body(const std::string& pattern) {
    std::string dump = compile(pattern).dump();
    const std::string prefix = "0: save 0\n";
    EXPECT_TRUE(dump.starts_with(prefix));
    EXPECT_TRUE(dump.ends_with(": match\n"));
    dump = dump.substr(prefix.size());
    dump.resize(dump.rfind('\n', dump.size() - 2) + 1);  // drop "match"
    EXPECT_TRUE(dump.ends_with(": save 1\n"));
    dump.resize(dump.size() < 2 ? 0 : dump.rfind('\n', dump.size() - 2) + 1);  // drop "save 1"
    std::string line;
    for (const char c : dump) line += c == '\n' ? std::string(" | ") : std::string(1, c);
    return line.substr(0, line.size() < 3 ? 0 : line.size() - 3);
}

TEST(Compiler, WholeProgramFrame) {
    EXPECT_EQ(compile("a").dump(), "0: save 0\n1: byte 'a'\n2: save 1\n3: match\n");
    EXPECT_EQ(compile("").dump(), "0: save 0\n1: save 1\n2: match\n");
}

TEST(Compiler, GoldenListings) {
    struct Golden {
        std::string pattern, listing;
    };
    const std::vector<Golden> cases = {
        {"ab", "1: byte 'a' | 2: byte 'b'"},
        {"[a-c]", "1: class [a-c]"},
        {".", "1: class [^\\n]"},
        {"^a$", "1: assert_begin | 2: byte 'a' | 3: assert_end"},
        // Alternation: the left branch is preferred; n-ary is a chain of splits.
        {"a|b", "1: split 2, 4 | 2: byte 'a' | 3: jmp 5 | 4: byte 'b'"},
        {"a|b|c",
         "1: split 2, 4 | 2: byte 'a' | 3: jmp 8 | 4: split 5, 7 | 5: byte 'b' | 6: jmp 8 | "
         "7: byte 'c'"},
        {"a|", "1: split 2, 4 | 2: byte 'a' | 3: jmp 4"},
        // Greedy prefers the body, lazy prefers the exit.
        {"a*", "1: split 2, 4 | 2: byte 'a' | 3: jmp 1"},
        {"a*?", "1: split 4, 2 | 2: byte 'a' | 3: jmp 1"},
        {"a+", "1: byte 'a' | 2: split 1, 3"},
        {"a+?", "1: byte 'a' | 2: split 3, 1"},
        {"a?", "1: split 2, 3 | 2: byte 'a'"},
        {"a??", "1: split 3, 2 | 2: byte 'a'"},
        // Counted repeats are copies.
        {"a{0}", ""},
        {"a{3}", "1: byte 'a' | 2: byte 'a' | 3: byte 'a'"},
        {"a{2,}", "1: byte 'a' | 2: byte 'a' | 3: split 2, 4"},
        // Optional copies are nested: every split exits to the same place.
        {"a{1,3}", "1: byte 'a' | 2: split 3, 6 | 3: byte 'a' | 4: split 5, 6 | 5: byte 'a'"},
        {"a{1,3}?", "1: byte 'a' | 2: split 6, 3 | 3: byte 'a' | 4: split 6, 5 | 5: byte 'a'"},
        {"(?:a{2}){2}", "1: byte 'a' | 2: byte 'a' | 3: byte 'a' | 4: byte 'a'"},
        // Groups: slots 2k and 2k + 1. A copied group reuses its slots.
        {"(a)(b)", "1: save 2 | 2: byte 'a' | 3: save 3 | 4: save 4 | 5: byte 'b' | 6: save 5"},
        {"(?:a)", "1: byte 'a'"},
        {"(a){2}", "1: save 2 | 2: byte 'a' | 3: save 3 | 4: save 2 | 5: byte 'a' | 6: save 3"},
        // A star over a nullable body becomes (e+)?: two different splits.
        {"(?:a?)*", "1: split 2, 5 | 2: split 3, 4 | 3: byte 'a' | 4: split 2, 5"},
        {"(?:a?)*?", "1: split 5, 2 | 2: split 3, 4 | 3: byte 'a' | 4: split 5, 2"},
        {"(?:)*", "1: split 2, 3 | 2: split 2, 3"},
        // The worked example in docs/03-compiler.md.
        {"a(b|c)*d",
         "1: byte 'a' | 2: split 3, 10 | 3: save 2 | 4: split 5, 7 | 5: byte 'b' | 6: jmp 8 | "
         "7: byte 'c' | 8: save 3 | 9: jmp 2 | 10: byte 'd'"},
    };
    for (const Golden& c : cases) {
        SCOPED_TRACE("pattern: " + c.pattern);
        EXPECT_EQ(body(c.pattern), c.listing);
    }
}

TEST(Compiler, SlotCount) {
    EXPECT_EQ(compile("a").num_slots, 2u);
    EXPECT_EQ(compile("(a)(?:b)((c))").num_slots, 8u);
}

TEST(Compiler, Nullable) {
    const auto is_nullable = [](const std::string& p) {
        return kleene::nullable(kleene::parse(p).root);
    };
    for (const char* p : {"", "a*", "a?", "a{0,3}", "()", "^", "$", "a|", "a*b*", "(a*)+", "^$"}) {
        EXPECT_TRUE(is_nullable(p)) << p;
    }
    for (const char* p : {"a", ".", "a+", "a*b", "a|b", "(a)", "a{2}", "^a"}) {
        EXPECT_FALSE(is_nullable(p)) << p;
    }
}

TEST(Compiler, AnchoredBegin) {
    for (const char* p : {"^", "^a", "(^a)", "(?:^a|^b)", "(^a)+b", "(?:^a){2,3}", "^a|^b"}) {
        EXPECT_TRUE(compile(p).anchored_begin) << p;
    }
    for (const char* p : {"a", "^a|b", "a|^b", "(^a)*b", "(^a)?b", "a^", "", "$^"}) {
        EXPECT_FALSE(compile(p).anchored_begin) << p;
    }
}

TEST(Compiler, LiteralPrefix) {
    const auto prefix = [](const std::string& pattern) { return compile(pattern).prefix; };
    EXPECT_EQ(prefix("abc"), "abc");
    EXPECT_EQ(prefix("a(bc)d*"), "abc");
    EXPECT_EQ(prefix("ab+c"), "ab");
    EXPECT_EQ(prefix("(?:ab){2}"), "abab");
    // Nothing that is optional or has alternatives may be part of it.
    for (const char* p : {"", "a?b", "a*b", "a|ab", "[ab]c", "(?:a|b)c", "^ab", "$a"}) {
        EXPECT_EQ(prefix(p), "") << p;
    }
}

TEST(Compiler, SizeGuard) {
    const auto compiles = [](const std::string& pattern) {
        try {
            compile(pattern);
            return true;
        } catch (const kleene::SyntaxError& error) {
            EXPECT_STREQ(error.what(), "pattern too large");
            return false;
        }
    };
    std::string pattern;
    for (int i = 0; i < 99; ++i) pattern += "a{1000}";
    EXPECT_TRUE(compiles(pattern));  // 99,000 instructions plus the frame
    pattern += "a{1000}a{1000}";
    EXPECT_FALSE(compiles(pattern));

    // The limit is exact, and it counts the frame.
    const kleene::ParseResult parsed = kleene::parse("a{7}");
    EXPECT_EQ(kleene::compile(parsed.root, 0, 10).insts.size(), 10u);
    EXPECT_THROW(kleene::compile(parsed.root, 0, 9), kleene::SyntaxError);
}

}  // namespace
