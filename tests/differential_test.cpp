// differential_test.cpp: runs random patterns through kleene and RE2 and compares everything.
//
// Usage: differential [--pairs=N] [--seed=S]
//
// This is the strongest correctness evidence in the project. RE2 is an independent, widely
// used implementation of the same semantics, so for each random (pattern, text) pair the two
// must agree on the match, on every capture group and on every match that find_all returns.
// A mismatch is shrunk to a minimal reproducer before it is printed.
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kleene/regex.h"
#include "match_cases.h"
#include "random_patterns.h"
#include "re2_reference.h"

namespace {

using ::to_spans;  // the overloads below would otherwise hide the one in match_cases.h
using kleene::Engine;
using kleene::Match;
using kleene::Regex;

uint64_t backtracker_aborts = 0;
uint64_t re2_contradictions = 0;
uint64_t find_all_switches = 0;

std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        const auto b = static_cast<unsigned char>(c);
        const char* hex = "0123456789abcdef";
        if (b >= 0x20 && b < 0x7f) {
            out += c;
        } else {
            out += std::string("\\x") + hex[b / 16] + hex[b % 16];
        }
    }
    return out + "\"";
}

std::string to_spans(const std::vector<Match>& matches) {
    std::string out;
    for (const Match& match : matches) out += "{" + to_spans(std::optional(match)) + "}";
    return out;
}

std::string to_spans(bool matched) {
    return matched ? "yes" : "no";
}

// Everything RE2 has to say about one (pattern, text) pair.
struct Answers {
    std::optional<Match> search, full;
    std::vector<Match> all;
};

Answers ask_re2(const RE2& re, const std::string& text) {
    return {re2_search(re, text), re2_search(re, text, 0, RE2::ANCHOR_BOTH),
            re2_find_all(re, text)};
}

// The same, but asked through the fully grouped pattern; the extra groups are then removed.
Answers ask_re2_grouped(const PatternTree& tree, const std::string& text) {
    int count = 0;
    std::vector<size_t> original;
    const auto re = make_re2(to_fully_grouped_pattern(tree, count, original));
    Answers answers = ask_re2(*re, text);
    const auto keep_original = [&original](Match& match) {
        Match kept{match.whole, {match.whole}};
        for (const size_t group : original) kept.groups.push_back(match.groups[group]);
        match = kept;
    };
    if (answers.search) keep_original(*answers.search);
    if (answers.full) keep_original(*answers.full);
    for (Match& match : answers.all) keep_original(match);
    return answers;
}

// Describes the first difference between kleene and the expected answers, "" if there is none.
std::string compare(const Regex& regex, const std::string& text, const Answers& expected) {
    std::string out;
    const auto check = [&out](const std::string& what, const auto& ours, const auto& theirs) {
        if (out.empty() && !(ours == theirs)) {
            out = what + ": kleene=" + to_spans(ours) + " re2=" + to_spans(theirs);
        }
    };
    check("search (Pike)", regex.search(text, Engine::PikeVM), expected.search);
    check("search (Auto)", regex.search(text), expected.search);
    check("is_match", regex.is_match(text), expected.search.has_value());
    // Tiny budgets, so that clearing the cache and falling back are tested as well.
    for (const size_t budget : {0u, 1000u}) {
        check("DFA, small cache", kleene::debug::dfa_is_match(regex, text, budget, nullptr),
              expected.search.has_value());
    }
    check("full_match", regex.full_match(text), expected.full.has_value());
    // find_all has two methods. Force each of them, and also let it choose.
    using kleene::debug::AllMatches;
    kleene::debug::Stats all_stats;
    check("find_all, one by one",
          kleene::debug::find_all(regex, text, AllMatches::OneByOne, nullptr), expected.all);
    check("find_all, two passes",
          kleene::debug::find_all(regex, text, AllMatches::TwoPasses, nullptr), expected.all);
    check("find_all, auto", kleene::debug::find_all(regex, text, AllMatches::Auto, &all_stats),
          expected.all);
    if (all_stats.used_two_passes) ++find_all_switches;
    for (const bool anchored : {false, true}) {
        kleene::debug::Stats stats;
        const auto match = kleene::debug::backtrack_search(regex, text, anchored, &stats, 20'000);
        if (stats.aborted) {
            ++backtracker_aborts;
        } else {
            check(anchored ? "backtracker (full)" : "backtracker", match,
                  anchored ? expected.full : expected.search);
        }
    }
    return out;
}

// One pattern, compiled by both libraries.
struct Pair {
    PatternTree tree;
    std::unique_ptr<RE2> re2;
    std::optional<Regex> regex;

    explicit Pair(const PatternTree& pattern) : tree(pattern), re2(make_re2(to_pattern(pattern))) {
        try {
            regex.emplace(to_pattern(pattern));
        } catch (const kleene::SyntaxError&) {
        }
    }

    // Returns "" if kleene agrees with RE2.
    //
    // For rare patterns with nested empty loops, RE2 contradicts itself: (?:b{0}|1+?)* on "1"
    // matches [0,0), but with parentheses around the whole pattern it matches [0,1). There is
    // no single RE2 answer to agree with then. So a disagreement is excused, and counted, only
    // if RE2 gives exactly kleene's answers for the fully grouped form of the same pattern.
    std::string disagreement(const std::string& text) const {
        if (re2->ok() != regex.has_value()) return "only one of them accepts the pattern";
        if (!regex) return "";
        const std::string difference = compare(*regex, text, ask_re2(*re2, text));
        if (difference.empty()) return "";
        if (!compare(*regex, text, ask_re2_grouped(tree, text)).empty()) return difference;
        ++re2_contradictions;
        return "";
    }
};

bool read_option(const std::string& arg, const std::string& name, uint64_t& value) {
    if (!arg.starts_with(name)) return false;
    value = std::stoull(arg.substr(name.size()));
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    uint64_t pairs = 100'000, seed = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (!read_option(arg, "--pairs=", pairs) && !read_option(arg, "--seed=", seed)) {
            std::cerr << "usage: differential [--pairs=N] [--seed=S]\n";
            return 2;
        }
    }

    constexpr uint64_t kTextsPerPattern = 5, kMaxReports = 10;
    RandomPatterns random(seed);
    uint64_t mismatches = 0, matched = 0, done = 0;
    while (done < pairs && mismatches < kMaxReports) {
        PatternTree tree = random.pattern();
        const Pair pair(tree);
        for (uint64_t i = 0; i < kTextsPerPattern && done < pairs; ++i, ++done) {
            std::string text = random.text();
            if (pair.regex && pair.regex->is_match(text)) ++matched;
            if (pair.disagreement(text).empty()) continue;
            ++mismatches;
            shrink(tree, text, [](const PatternTree& p, const std::string& t) {
                return !Pair(p).disagreement(t).empty();
            });
            std::cout << "MISMATCH pattern=" << quoted(to_pattern(tree)) << " text=" << quoted(text)
                      << "\n  " << Pair(tree).disagreement(text) << "\n";
            break;
        }
    }
    std::cout << done << " pairs, seed " << seed << ": " << mismatches << " mismatches (" << matched
              << " pairs matched, RE2 contradicted itself on " << re2_contradictions
              << ", backtracker skipped " << backtracker_aborts << ", find_all switched "
              << find_all_switches << " times)\n";
    return mismatches == 0 ? 0 : 1;
}
