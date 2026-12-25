// klint.cpp: command line front end of the ReDoS linter (src/lint.cpp).
//
// Usage: klint PATTERN
// Prints the verdict, the worst attack found, the measured step counts and a hint. It exits
// with 0 if the pattern looks linear, 1 if it is risky, and 2 if it can't be checked.
#include <iomanip>
#include <iostream>
#include <string>

#include "lint.h"
#include "parser.h"

namespace {

std::string escaped(const std::string& text) {
    std::string out;
    for (const char c : text) out += kleene::byte_name(static_cast<unsigned char>(c));
    return "\"" + out + "\"";
}

std::string cell(uint64_t steps, bool aborted) {
    return (aborted ? "> " : "") + std::to_string(steps - (aborted ? 1 : 0));
}

void print(const std::string& pattern, const kleene::LintReport& report) {
    std::cout << "pattern:  " << pattern << "\nverdict:  " << kleene::verdict_name(report) << '\n';
    if (report.verdict == kleene::Verdict::Unsupported) {
        std::cout << "reason:   " << report.reason << '\n';
        return;
    }
    if (report.expensive) {
        std::cout << "warning:  over a million steps on a short text (baseline: "
                  << report.baseline_steps << ").\n"
                  << "          The cost comes from the size of the pattern, not of the text.\n";
    }
    if (!report.rows.empty()) {
        std::cout << "attack:   " << escaped(report.attack.prefix) << " + "
                  << escaped(report.attack.pump) << " * k + " << escaped(report.attack.suffix)
                  << '\n';
        if (!report.hint.empty()) std::cout << "cause:    " << report.hint << '\n';
        std::cout << "\n     k   steps (whole text)   steps (search anywhere)\n";
        for (const kleene::LintRow& row : report.rows) {
            std::cout << std::setw(6) << row.k << std::setw(21) << cell(row.steps, row.aborted)
                      << std::setw(26) << cell(row.unanchored, row.unanchored_aborted) << '\n';
        }
        std::cout
            << "\nThe verdict uses the first column. Searching anywhere adds up to one degree\n"
               "for almost any pattern, because the search restarts at every position.\n";
    }
    std::cout
        << "These are the costs in a backtracking engine (PCRE, std::regex, Python, JavaScript).\n"
           "kleene itself always runs in linear time. LINEAR means that no attack was found.\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: klint PATTERN\n";
        return 2;
    }
    const kleene::LintReport report = kleene::lint(argv[1]);
    print(argv[1], report);
    if (report.verdict == kleene::Verdict::Unsupported) return 2;
    return report.verdict == kleene::Verdict::Linear && !report.expensive ? 0 : 1;
}
