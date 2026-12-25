// parser_test.cpp: tests of the parser (src/parser.cpp).
//
// Three layers: (1) accepted patterns, compared with their printed AST; (2) rejected patterns,
// compared with the message and position; (3) agreement with RE2 on what is a valid pattern,
// on a list of edge cases and on random strings (only if RE2 is installed).
#include "parser.h"

#include <gtest/gtest.h>

#include <optional>
#include <random>
#include <string>
#include <vector>

#include "kleene/regex.h"

#ifdef KLEENE_HAVE_RE2
#include "re2_reference.h"
#endif

namespace {

using namespace std::string_literals;

std::string ast(const std::string& pattern) {
    return kleene::to_string(kleene::parse(pattern).root);
}

std::optional<kleene::SyntaxError> syntax_error(const std::string& pattern) {
    try {
        kleene::parse(pattern);
    } catch (const kleene::SyntaxError& error) {
        return error;
    }
    return std::nullopt;
}

struct Accepted {
    std::string pattern, ast;
};

void check(const std::vector<Accepted>& cases) {
    for (const Accepted& c : cases) {
        SCOPED_TRACE("pattern: " + c.pattern);
        EXPECT_NO_THROW(EXPECT_EQ(ast(c.pattern), c.ast));
    }
}

TEST(Parser, LiteralsAndConcatenation) {
    check({
        {"", "empty"},
        {"a", "'a'"},
        {"abc", "cat('a' 'b' 'c')"},
        {"\xff", R"('\xff')"},
        {"a\0b"s, R"(cat('a' '\x00' 'b'))"},
        {"a}", "cat('a' '}')"},
        {"a]", R"(cat('a' '\]'))"},
        {"a-b", R"(cat('a' '\-' 'b'))"},
    });
}

TEST(Parser, Escapes) {
    check({
        {R"(\.\*\+\?)", "cat('.' '*' '+' '?')"},
        {R"(\(\)\{\}\|)", "cat('(' ')' '{' '}' '|')"},
        {R"(\[\]\\\-)", R"(cat('\[' '\]' '\\' '\-'))"},
        {R"(\^\$\/\_\ )", R"(cat('\^' '$' '/' '_' ' '))"},
        {R"(\n\t\r\f\v)", R"(cat('\n' '\x09' '\x0d' '\x0c' '\x0b'))"},
        {R"(\x41\x00\xfF)", R"(cat('A' '\x00' '\xff'))"},
        {R"(\x414)", "cat('A' '4')"},
    });
}

TEST(Parser, ClassShorthands) {
    check({
        {".", R"([^\n])"},
        {R"(\d)", "[0-9]"},
        {R"(\D)", "[^0-9]"},
        {R"(\w)", "[0-9A-Z_a-z]"},
        {R"(\W)", "[^0-9A-Z_a-z]"},
        {R"(\s)", R"([\x09\n\x0c\x0d ])"},  // no \x0b (\v), as in RE2
        {R"(\S)", R"([^\x09\n\x0c\x0d ])"},
    });
}

TEST(Parser, Classes) {
    check({
        {"[abc]", "[a-c]"},
        {"[a-z0-9_]", "[0-9_a-z]"},
        {"[^a]", "[^a]"},
        {"[]a]", R"([\]a])"},
        {"[^]a]", R"([^\]a])"},
        {"[a-]", R"([\-a])"},
        {"[-a]", R"([\-a])"},
        {"[^-a]", R"([^\-a])"},
        {"[a-b-c]", R"([\-a-c])"},
        {"[+--]", R"([+-\-])"},
        {R"([\d.])", "[.0-9]"},
        {R"([\d-a])", R"([\-0-9a])"},
        {R"([\D])", "[^0-9]"},
        {R"([\]])", R"([\]])"},
        {R"([a\-z])", R"([\-az])"},
        {R"([\x41-\x43])", "[A-C]"},
        {"[.*+?(){}|$]", "[$(-+.?{-}]"},
        {"[a^]", R"([\^a])"},  // a set of two bytes, not a negation
        {"[[a]", R"([\[a])"},
        {"[[:a]", R"([:\[a])"},
        {R"([^\d\D])", "[]"},  // matches nothing, but it is valid, as in RE2
    });
}

TEST(Parser, IgnoringCase) {
    check({
        {"(?i)a1", "cat([Aa] '1')"},
        {"a(?i)b(?-i)c", "cat('a' [Bb] 'c')"},
        {"(a(?i)b)c", "cat(group1(cat('a' [Bb])) 'c')"},  // ends with the group
        {"(?i:a)b", "cat(group([Aa]) 'b')"},
        {"(?i)(?-i:a)b", "cat(group('a') [Bb])"},
        {"a(?i)|b", "alt('a' [Bb])"},  // but not at a '|'
        {"(?i)[^k]", "[^Kk]"},
        {"(?i)[x-z1]", "[1X-Zx-z]"},
        {"(?i)\\x41", "[Aa]"},
        {"(?i)\xe9", R"('\xe9')"},
        {"(?i)", "empty"},
        {R"(\b\B)", R"(cat(\b \B))"},
        {R"(\b*)", R"(*(\b))"},
    });
}

TEST(Parser, Quantifiers) {
    check({
        {"a*", "*('a')"},
        {"a+", "+('a')"},
        {"a?", "?('a')"},
        {"a*?", "*?('a')"},
        {"a+?", "+?('a')"},
        {"a??", "?\?('a')"},
        {"a{3}", "{3}('a')"},
        {"a{3,}", "{3,}('a')"},
        {"a{3,5}", "{3,5}('a')"},
        {"a{3,5}?", "{3,5}?('a')"},
        {"a{0}", "{0}('a')"},
        {"a{1000}", "{1000}('a')"},
        {"a{0,1}", "?('a')"},
        {"ab*", "cat('a' *('b'))"},
        {"(a*)*", "*(group1(*('a')))"},
        {"^*", "*(^)"},
        {"$+", "+($)"},
        {"^{2}", "{2}(^)"},
    });
}

TEST(Parser, BraceIsLiteralUnlessItIsAQuantifier) {
    check({
        {"{", "'{'"},
        {"{a", "cat('{' 'a')"},
        {"a{", "cat('a' '{')"},
        {"a{x}", "cat('a' '{' 'x' '}')"},
        {"a{1,x}", "cat('a' '{' '1' ',' 'x' '}')"},
        {"a{,5}", "cat('a' '{' ',' '5' '}')"},
        {"a{1", "cat('a' '{' '1')"},
        {"a{01}", "cat('a' '{' '0' '1' '}')"},
        {"a*{x}", "cat(*('a') '{' 'x' '}')"},
        {"{}", "cat('{' '}')"},
    });
}

TEST(Parser, AlternationGroupsAndPrecedence) {
    check({
        {"a|b", "alt('a' 'b')"},
        {"a|b|c", "alt('a' 'b' 'c')"},
        {"ab|cd*", "alt(cat('a' 'b') cat('c' *('d')))"},
        {"a|", "alt('a' empty)"},
        {"|a", "alt(empty 'a')"},
        {"a||b", "alt('a' empty 'b')"},
        {"()", "group1(empty)"},
        {"(|)", "group1(alt(empty empty))"},
        {"(?:a)", "group('a')"},
        {"(?:ab)+", "+(group(cat('a' 'b')))"},
        {"^a$", "cat(^ 'a' $)"},
        {"^a|b", "alt(cat(^ 'a') 'b')"},
        {"a(b|c)*d", "cat('a' *(group1(alt('b' 'c'))) 'd')"},
    });
}

TEST(Parser, GroupsAreNumberedByOpeningParenthesis) {
    EXPECT_EQ(ast("((a)(?:b))(c)"), "cat(group1(cat(group2('a') group('b'))) group3('c'))");
    EXPECT_EQ(kleene::parse("((a)(?:b))(c)").num_groups, 3);
    EXPECT_EQ(kleene::parse("(?:a)").num_groups, 0);
}

TEST(Parser, NodesRememberTheirPosition) {
    const kleene::Node root = kleene::parse("ab(c+)").root;
    const kleene::Node& group = root.children[2];
    EXPECT_EQ(root.pos, 0u);
    EXPECT_EQ(group.pos, 2u);
    EXPECT_EQ(group.children[0].pos, 3u);  // the repeat starts where its atom starts
}

TEST(Parser, TreePrinter) {
    EXPECT_EQ(kleene::to_tree(kleene::parse("a(b|c)*").root),
              "cat\n  'a'\n  *\n    group1\n      alt\n        'b'\n        'c'\n");
}

TEST(Parser, RejectsWithReasonAndPosition) {
    struct Rejected {
        std::string pattern, message_part;
        size_t pos;
    };
    const std::vector<Rejected> cases = {
        // Malformed patterns.
        {"a)", "unexpected ')'", 1},
        {"(a", "missing ')'", 0},
        {"a(b(c)", "missing ')'", 1},
        {"(?", "missing ')'", 0},
        {"(?:", "missing ')'", 0},
        {"*a", "nothing to repeat", 0},
        {"a|*", "nothing to repeat", 2},
        {"(+)", "nothing to repeat", 1},
        {"{2}a", "nothing to repeat", 0},
        {"a**", "stacked quantifier", 2},
        {"a+*", "stacked quantifier", 2},
        {"a???", "stacked quantifier", 3},
        {"a{2}{3}", "stacked quantifier", 4},
        {"a{1001}", "over 1000", 1},
        {"a{1,1001}", "over 1000", 1},
        {"a{99999999999}", "over 1000", 1},
        {"a{5,2}", "reversed", 1},
        {"[z-a]", "range is reversed", 1},
        {"x[a--]", "range is reversed", 2},
        {R"([a-\d])", "can't end a range", 3},
        {"x[", "missing ']'", 1},
        {"[]", "missing ']'", 0},
        {"[^]", "missing ']'", 0},
        {"[a-", "missing ']'", 0},
        {"a\\", "trailing backslash", 1},
        {R"(a\x4)", "two hex digits", 1},
        {R"(\xg1)", "two hex digits", 0},
        {"\\\x80", "only ASCII", 0},
        // Deliberately unsupported features.
        {R"((a)\1)", "backreferences are not supported: they can't be matched in linear", 3},
        {"a(?=b)", "lookahead is not supported", 1},
        {"a(?!b)", "lookahead is not supported", 1},
        {"(?<=a)b", "lookbehind is not supported", 0},
        {"(?<!a)b", "lookbehind is not supported", 0},
        {"(?>a)", "atomic groups are not supported", 0},
        {"a*+", "possessive", 2},
        {"a{2}+", "possessive", 4},
        {"(?P<n>a)", "named groups are not supported", 0},
        {"(?<n>a)", "named groups are not supported", 0},
        {"(?s)a", "the only flag supported is i", 0},
        {"(?im)a", "the only flag supported is i", 0},
        {"a(?i)*", "a quantifier after a flag", 5},
        {R"([\b])", "not supported inside a class", 1},
        {R"(a\0)", "octal escapes are not supported", 1},
        {R"(\07)", "octal escapes are not supported", 0},
        {R"(\x{41})", "use \\xHH", 0},
        {R"(\Aa\z)", "escape \\A is not supported", 0},
        {R"(\Q.\E)", "escape \\Q is not supported", 0},
        {R"(\pN)", "escape \\p is not supported", 0},
        {"[[:alpha:]]", "POSIX classes", 1},
        {"[a[:digit:]b]", "POSIX classes", 2},
    };
    for (const Rejected& c : cases) {
        SCOPED_TRACE("pattern: " + c.pattern);
        const std::optional<kleene::SyntaxError> error = syntax_error(c.pattern);
        ASSERT_TRUE(error.has_value());
        EXPECT_NE(std::string(error->what()).find(c.message_part), std::string::npos)
            << "message was: " << error->what();
        EXPECT_EQ(error->pos, c.pos);
    }
}

TEST(Parser, NestedRepeatCountsAreCapped) {
    EXPECT_FALSE(syntax_error("((a{10}){10}){10}"));  // exactly 1000
    EXPECT_FALSE(syntax_error("(a{1000})*"));         // * copies its body once
    EXPECT_FALSE(syntax_error("(a{1000}){0}"));
    EXPECT_FALSE(syntax_error("a{1000}a{1000}"));  // side by side adds up, doesn't multiply
    EXPECT_TRUE(syntax_error("((a{10}){10}){11}"));
    EXPECT_TRUE(syntax_error("(a{0,1000}){2}"));
    EXPECT_TRUE(syntax_error("(a{2,}){501}"));
    // Emits no instructions at all, so the compiler's size guard would never notice it.
    EXPECT_TRUE(syntax_error("(?:(?:(?:){1000}){1000}){1000}"));
}

std::string nested(size_t depth) {
    return std::string(depth, '(') + "a" + std::string(depth, ')');
}

TEST(Parser, NestingDepthIsCapped) {
    EXPECT_FALSE(syntax_error(nested(1000)));
    const std::optional<kleene::SyntaxError> error = syntax_error(nested(1001));
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(error->pos, 1000u);
    EXPECT_TRUE(syntax_error(std::string(1'000'000, '(')));  // must not overflow the stack
    // Depth counts open groups, not all groups.
    std::string siblings;
    for (int i = 0; i < 2000; ++i) siblings += "(a)";
    EXPECT_FALSE(syntax_error(siblings));
}

#ifdef KLEENE_HAVE_RE2

bool re2_accepts(const std::string& pattern) {
    return make_re2(pattern)->ok();
}

TEST(ParserVsRe2, IntentionalDifferences) {
    // RE2 accepts all of these and kleene rejects them. docs/decisions.md says why.
    const std::vector<std::string> only_re2 = {
        "a(?i)*",   "(?s)a",  R"(\Aa)",    R"(a\z)",  R"(\a)",          R"(\C)",
        R"(\Q.\E)", R"(\pN)", R"(\x{41})", R"(\07)",  R"(\0)",          "[[:alpha:]]",
        "(?im)a",   "(?ii)a", "(?P<n>a)",  "(?<n>a)", "a{99999999999}", nested(1001),
    };
    for (const std::string& pattern : only_re2) {
        SCOPED_TRACE("pattern: " + pattern.substr(0, 40));
        EXPECT_TRUE(re2_accepts(pattern));
        EXPECT_TRUE(syntax_error(pattern));
    }
}

// Every message for a deliberate omission contains "not supported". So for any string:
// if kleene accepts it, RE2 must too; if kleene calls it malformed, RE2 must reject it.
// One test per seed, so that ctest can run them in parallel.
class ParserVsRe2Random : public testing::TestWithParam<unsigned> {};

TEST_P(ParserVsRe2Random, AgreesOnWhatIsValid) {
    const std::vector<std::string> pieces = {
        "a",     "b",    "z", "(",   ")",   "(?:", "[",    "]",    "[^",   "{",     "}",   "{2}",
        "{1,3}", "{40}", ",", "0",   "1",   "*",   "+",    "?",    "|",    "^",     "$",   "\\",
        "-",     ".",    ":", "\\d", "\\W", "\\n", "\\x4", "\x80", "(?i)", "(?-i:", "\\b", "\\B",
    };
    std::mt19937 rng(GetParam());
    std::uniform_int_distribution<size_t> piece(0, pieces.size() - 1), length(1, 9);
    int accepted = 0;
    for (int i = 0; i < 12'500; ++i) {
        std::string pattern;
        for (size_t n = length(rng); n > 0; --n) pattern += pieces[piece(rng)];
        const std::optional<kleene::SyntaxError> error = syntax_error(pattern);
        if (error && std::string(error->what()).find("not supported") != std::string::npos)
            continue;
        accepted += !error;
        ASSERT_EQ(!error, re2_accepts(pattern))
            << "pattern: " << testing::PrintToString(pattern)
            << "\nkleene: " << (error ? error->what() : "accepts");
    }
    EXPECT_GT(accepted, 1'250);  // guards against a generator that only makes garbage
}

INSTANTIATE_TEST_SUITE_P(Seeds, ParserVsRe2Random, testing::Range(1u, 5u));

#endif  // KLEENE_HAVE_RE2

}  // namespace
