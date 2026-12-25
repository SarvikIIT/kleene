// steps.cpp: reruns the step counts from the Cloudflare postmortem with kleene's backtracker.
//
// Usage: steps > bench/results/steps.csv
//
// The postmortem counted with Perl's Regexp::Debugger; kleene counts VM instructions. So the
// growth should agree, not the exact numbers. Source: docs/refs/cloudflare.md.
#include <iostream>
#include <string>

#include "kleene/regex.h"

int main() {
    struct Row {
        std::string pattern, description, text;
        int postmortem_steps;
    };
    const std::string xs(20, 'x');
    const Row rows[] = {
        {".*.*=.*", "x=x", "x=x", 23},
        {".*.*=.*", "x=xx", "x=xx", 33},
        {".*.*=.*", "x=xxx", "x=xxx", 45},
        {".*.*=.*", "x= and 20 x", "x=" + xs, 555},
        {".*.*=.*", "20 x without =", xs, 4067},
        {".*.*=.*;", "x=x", "x=x", 90},
        {".*.*=.*;", "x= and 20 x", "x=" + xs, 5353},
    };
    std::cout << "pattern,text,postmortem_steps,kleene_backtracker_steps,kleene_pike_steps\n";
    for (const Row& row : rows) {
        const kleene::Regex regex(row.pattern);
        kleene::debug::Stats backtrack, pike;
        kleene::debug::backtrack_search(regex, row.text, false, &backtrack, 1'000'000);
        kleene::debug::pike_search(regex, row.text, &pike);
        std::cout << row.pattern << ',' << row.description << ',' << row.postmortem_steps << ','
                  << backtrack.steps << ',' << pike.steps << '\n';
    }
}
