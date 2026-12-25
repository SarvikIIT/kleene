// match_cases.h: one table of (pattern, text, expected match), run against every engine.
//
// `spans` lists the whole match and then each group as "begin-end", or "x" for a group that
// took no part. An empty string means no match. The expectations were written by hand, and
// backtrack_test.cpp checks the whole table against RE2, so a mistake here can't hide.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kleene/regex.h"

struct MatchCase {
    std::string pattern, text, spans;
};

inline std::string to_spans(const std::optional<kleene::Match>& match) {
    std::string out;
    if (!match) return out;
    for (const std::optional<kleene::Span>& group : match->groups) {
        if (!out.empty()) out += ' ';
        out += group ? std::to_string(group->begin) + "-" + std::to_string(group->end) : "x";
    }
    return out;
}

inline const std::vector<MatchCase>& match_cases() {
    using namespace std::string_literals;
    static const std::vector<MatchCase> cases = {
        // Literals, and leftmost wins
        {"", "", "0-0"},
        {"", "abc", "0-0"},
        {"a", "a", "0-1"},
        {"a", "", ""},
        {"a", "b", ""},
        {"abc", "xxabcxx", "2-5"},
        {"abc", "ababc", "2-5"},
        {"aa", "aaaa", "0-2"},
        {"\\x00b", "a\0b"s, "1-3"},
        {"\xff", "a\xff", "1-2"},
        // Classes
        {".", "\n", ""},
        {".", "\na", "1-2"},
        {"[^a]", "a\n", "1-2"},
        {"[a-c]+", "xxabcabcx", "2-8"},
        {"\\d+", "abc123def", "3-6"},
        {"\\w+", "  foo_1 bar", "2-7"},
        {"\\s", "a\vb c", "3-4"},
        {"\\S+", "  ab\tc", "2-4"},
        {"\\D+", "12ab34", "2-4"},
        {"[^\\d\\D]", "abc", ""},
        {"[\\x80-\\xff]+", "a\x80\xfe z", "1-3"},
        // Anchors
        {"^", "abc", "0-0"},
        {"$", "abc", "3-3"},
        {"^$", "", "0-0"},
        {"^$", "a", ""},
        {"$^", "", "0-0"},
        {"$^", "a", ""},
        {"^abc$", "abc", "0-3"},
        {"^abc$", "abcd", ""},
        {"^b", "ab", ""},
        {"b$", "ab", "1-2"},
        {"b$", "bab", "2-3"},
        {"a$", "a\n", ""},
        {"a$b", "ab", ""},
        {"a^b", "ab", ""},
        {"^a|b", "xb", "1-2"},
        {"(^a)*b", "xb", "1-2 x"},
        {"(^a|b)+", "abb", "0-3 2-3"},
        // Word boundaries
        {"\\bfoo\\b", "food foo", "5-8"},
        {"\\bfoo\\b", "foo", "0-3"},
        {"\\bfoo\\b", "a_foo", ""},
        {"\\b", "", ""},
        {"\\b", " a", "1-1"},
        {"\\B", "", "0-0"},
        {"\\B", "ab", "1-1"},
        {"a\\b", "ab a!", "3-4"},
        {"a\\Bb", "ab", "0-2"},
        {"\\b\\w+\\b", "  ab_1 c", "2-6"},
        {"(\\b|x)*a", "xa", "0-2 0-1"},
        {"^\\b", "a", "0-0"},
        {"\\b$", "a", "1-1"},
        {"\\b$", "a ", ""},
        // Ignoring case
        {"(?i)get", "GeT", "0-3"},
        {"(?i)[a-c]+", "xAbCd", "1-4"},
        {"(?i)[^k]", "kKa", "2-3"},
        {"a(?i)b", "AbaB", "2-4"},
        {"(a(?i)b)c", "aBCaBc", "3-6 3-5"},
        {"(?i:a)b", "ABAb", "2-4"},
        {"(?i)a(?-i:b)c", "ABCAbC", "3-6"},
        {"(?i)a|b", "B", "0-1"},
        {"(?i)\\xe9", "\xc9", ""},  // only ASCII letters have two cases
        // Greedy and lazy
        {"a*", "aaa", "0-3"},
        {"a*", "baaa", "0-0"},
        {"a*?", "aaa", "0-0"},
        {"a+", "baaa", "1-4"},
        {"a+?", "aaa", "0-1"},
        {"a?", "aa", "0-1"},
        {"a??", "aa", "0-0"},
        {"a.*c", "abcbc", "0-5"},
        {"a.*?c", "abcbc", "0-3"},
        {"(a*)(a*)", "aaa", "0-3 0-3 3-3"},
        {"(a*?)(a*)", "aaa", "0-3 0-0 0-3"},
        {"(a+?)(a*)", "aaa", "0-3 0-1 1-3"},
        {"<(.+?)>", "<a><b>", "0-3 1-2"},
        {"<(.+)>", "<a><b>", "0-6 1-5"},
        // Counted repeats
        {"a{2}", "aaa", "0-2"},
        {"a{2}", "a", ""},
        {"a{2,}", "aaaa", "0-4"},
        {"a{2,3}", "aaaa", "0-3"},
        {"a{2,3}?", "aaaa", "0-2"},
        {"a{0}b", "ab", "1-2"},
        {"(ab){2,3}", "abababab", "0-6 4-6"},
        {"(a{1,2}){2}", "aaa", "0-3 2-3"},
        {"a{,3}", "a{,3}", "0-5"},
        // Alternation: the left branch wins, even if the right one is longer
        {"a|ab", "ab", "0-1"},
        {"ab|a", "ab", "0-2"},
        {"(a|ab)(c|bcd)", "abcd", "0-4 0-1 1-4"},
        {"(a|ab)(c|bcd)(d*)", "abcd", "0-4 0-1 1-4 4-4"},
        {"foo|bar|baz", "xbaz", "1-4"},
        {"|a", "a", "0-0"},
        {"a|", "ba", "0-0"},
        {"(?:a|b)c", "abc", "1-3"},
        // Groups: a repeated group keeps its last iteration; an unused one is unset
        {"(a)", "ba", "1-2 1-2"},
        {"(a)|(b)", "b", "0-1 x 0-1"},
        {"(a)|b", "b", "0-1 x"},
        {"(a|b)*", "abab", "0-4 3-4"},
        {"((a)|b)+", "ab", "0-2 1-2 0-1"},
        {"(a)?b", "b", "0-1 x"},
        {"((a)(b)?)*", "aba", "0-3 2-3 2-3 1-2"},
        {"(\\d+)-(\\d+)", "tel 12-345", "4-10 4-6 7-10"},
        {"a(b|c)*d", "xabcbd", "1-6 4-5"},
        // Loops over something that can match empty
        {"(a*)*", "b", "0-0 0-0"},
        {"(a*)*", "aa", "0-2 0-2"},
        {"(a*)+", "aa", "0-2 0-2"},
        // Perl and PCRE report 2-2 for the group in the next two marked cases: they run one more,
        // empty, iteration. RE2 and kleene do not. See docs/decisions.md.
        {"(a|)*", "aa", "0-2 1-2"},  // marked
        {"(|a)*", "aa", "0-0 0-0"},
        {"(|a)+", "aa", "0-0 0-0"},
        {"(?:c?\?)*", "ccbccc", "0-0"},
        {"(a?)*b", "aab", "0-3 1-2"},  // marked
        {"(a|){2,}", "aa", "0-2 1-2"},
        {"(?:\\s?|b){2,}", "  b", "0-3"},
        {"(|)*", "a", "0-0 0-0"},
        {"(^)*a", "a", "0-1 0-0"},
        // Patterns that hurt a backtracker (small enough here to finish)
        {"(a+)+b", "aaaaaaaac", ""},
        {"(a|aa)*b", "aaaaab", "0-6 4-5"},
        {".*.*=.*", "x=xx", "0-4"},
        {".*(?:.*=.*)", "ab=c\nd", "0-4"},
    };
    return cases;
}
