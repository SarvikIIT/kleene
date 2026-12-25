// lint_test.cpp: the linter's verdicts on a corpus of patterns with known behaviour.
#include "lint.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using kleene::lint;
using kleene::LintReport;
using kleene::Verdict;

#ifdef NDEBUG
constexpr uint64_t kLimit = 100'000'000;  // the default
constexpr bool kReducedLimit = false;
#else
// The sanitizers make a step about 50 times slower, so stop much earlier.
constexpr uint64_t kLimit = 500'000;
constexpr bool kReducedLimit = true;
#endif

struct Expected {
    std::string pattern;
    Verdict verdict;
    double min_degree = 0, max_degree = 100;
    bool expensive = false;
};

void PrintTo(const Expected& e, std::ostream* out) {
    *out << e.pattern;
}

class LintCorpus : public testing::TestWithParam<Expected> {};

TEST_P(LintCorpus, Verdict) {
    const Expected& expected = GetParam();
    // Recognizing an expensive baseline takes more than a million steps by definition.
    const LintReport report =
        lint(expected.pattern, expected.expensive ? std::max<uint64_t>(kLimit, 2'000'000) : kLimit);
    // With the reduced limit, the kind of growth may remain undetermined for a risky pattern.
    // Calling it linear would still be wrong.
    const bool severe_will_do = kReducedLimit && expected.verdict > Verdict::Linear;
    EXPECT_TRUE(report.verdict == expected.verdict ||
                (severe_will_do && report.verdict == Verdict::Severe))
        << expected.pattern << " got " << verdict_name(report)
        << ", attack: " << testing::PrintToString(report.attack.text(4));
    if (report.verdict == expected.verdict) {
        EXPECT_GE(report.degree, expected.min_degree);
        EXPECT_LE(report.degree, expected.max_degree);
    }
    EXPECT_EQ(report.expensive, expected.expensive);
    EXPECT_EQ(report.hint.empty(), report.verdict <= Verdict::Linear);
}

const std::string kCloudflareRule =
    R"((?:(?:\"|'|\]|\}|\\|\d|(?:nan|infinity|true|false|null|undefined|symbol|math)|\`|\-|\+)+)"
    R"([)]*;?((?:\s|-|~|!|{}|\|\||\+)*.*(?:.*=.*))))";

INSTANTIATE_TEST_SUITE_P(
    Patterns, LintCorpus,
    testing::Values(
        Expected{"(a+)+b", Verdict::Exponential}, Expected{"(a|a)*b", Verdict::Exponential},
        Expected{"(a|aa)*b", Verdict::Exponential}, Expected{"(\\w+\\s?)*$", Verdict::Exponential},
        Expected{"(a*)*b", Verdict::Exponential}, Expected{"x(foo|(ab?)+)+y", Verdict::Exponential},
        // Three loops compete for a run of "=", so the worst attack is cubic. With "x", as in
        // the postmortem, only the first two compete, and the growth is quadratic.
        Expected{".*(?:.*=.*)", Verdict::Polynomial, 2.7, 3.2},
        Expected{".*.*=.*", Verdict::Polynomial, 2.7, 3.2},
        Expected{kCloudflareRule, Verdict::Polynomial, 3.4, 4.3},
        Expected{"(a*b*)*c", Verdict::Exponential}, Expected{"(a|b?)*c", Verdict::Linear},
        Expected{"\\s*,?\\s*$", Verdict::Polynomial, 1.5, 2.3},
        Expected{".*.*.*.*.*.*=", Verdict::Polynomial, 3.5, 6.5},
        Expected{"^\\d+$", Verdict::Linear}, Expected{"[a-z]+@[a-z]+\\.com", Verdict::Linear},
        Expected{"abc|def", Verdict::Linear}, Expected{"(ab)*c", Verdict::Linear},
        Expected{"^(GET|POST) /\\S* HTTP/1\\.[01]$", Verdict::Linear},
        // Slow because of its own size, whatever the length of the text.
        Expected{"(a?){20}a{20}", Verdict::Linear, 0, 100, true}));

TEST(Lint, UnanchoredColumnIsOneDegreeHigher) {
    const LintReport report = lint("[a-z]+@[a-z]+\\.com", kLimit);
    ASSERT_EQ(report.rows.size(), 5u);
    const auto& before = report.rows[3];
    const auto& after = report.rows[4];
    EXPECT_LT(after.steps, 3 * before.steps);            // linear if it must match everything
    EXPECT_GT(after.unanchored, 3 * before.unanchored);  // quadratic if it can start anywhere
}

TEST(Lint, SevereWhenTheLimitComesTooEarly) {
    const LintReport report = lint("(a+)+b", 1'000);  // stops after k = 4
    EXPECT_EQ(report.verdict, Verdict::Severe);
}

TEST(Lint, UnsupportedPatternsSayWhy) {
    const LintReport report = lint("(a)\\1");
    EXPECT_EQ(report.verdict, Verdict::Unsupported);
    EXPECT_NE(report.reason.find("backreferences"), std::string::npos);
}

TEST(Lint, HintNamesTheCompetingRepeats) {
    EXPECT_EQ(lint(".*.*=.*", kLimit).hint,
              "'.*' at offset 0 and '.*' at offset 2 can both consume the same '=' characters");
    EXPECT_NE(lint("(a+)+b", kLimit).hint.find("nested repeats"), std::string::npos);
}

}  // namespace
