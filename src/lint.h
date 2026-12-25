// lint.h: finds patterns that are dangerous for backtracking engines (ReDoS).
//
// Pipeline: pattern -> Parser -> AST -> [Linter], which runs the backtracker on attack strings.
// See lint.cpp for the method and docs/07-linter.md for its limits.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kleene {

// Ordered from harmless to worst, so that verdicts can be compared.
enum class Verdict {
    Unsupported,  // kleene's parser rejects the pattern
    Linear,
    Polynomial,
    Severe,  // so expensive that the step limit came before the kind of growth was clear
    Exponential,
};

// The text prefix + pump * k + suffix.
struct Attack {
    std::string prefix, pump, suffix;
    std::string text(int k) const;
};

struct LintRow {
    int k;
    uint64_t steps;       // anchored: the pattern has to match the whole text
    bool aborted;         // the step limit was hit
    uint64_t unanchored;  // the same for a search anywhere in the text (for information)
    bool unanchored_aborted;
};

struct LintReport {
    Verdict verdict = Verdict::Linear;
    double degree = 0;   // estimated exponent of the growth; meaningful if Polynomial
    std::string reason;  // why the pattern is Unsupported
    Attack attack;       // the worst attack found; the pump is empty if there is none
    std::vector<LintRow> rows;
    std::string hint;             // plain-English explanation
    uint64_t baseline_steps = 0;  // cost of one short text: is it slow whatever the length?
    bool expensive = false;       // more than a million steps on a short text
};

LintReport lint(std::string_view pattern, uint64_t step_limit = 100'000'000);

// The verdict as text, e.g. "POLYNOMIAL (degree ~1.9)".
std::string verdict_name(const LintReport& report);

}  // namespace kleene
