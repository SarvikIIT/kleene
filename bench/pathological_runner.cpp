// pathological_runner.cpp: runs ONE hard case and prints how long it took.
//
// Usage: pathological_runner WORKLOAD ENGINE N
//
// Some libraries hang or crash on these cases, so each one gets its own process. The script
// run_isolated.sh starts them, stops those that take too long, and writes down what happened.
// Exit codes: 0 = finished (prints nanoseconds), 3 = the library hit its own limit,
// 5 = the library can't compile the pattern.
//
// Every measured search uses a newly compiled regex. kleene and RE2 build their DFA while they
// match, so searching the same text twice would hide that cost.
#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "adapters/engine.h"

namespace {

struct Case {
    std::string pattern, text;
};

// The regular expression from the Cloudflare postmortem, unaltered (docs/refs/cloudflare.md).
const std::string kCloudflareRule =
    R"((?:(?:\"|'|\]|\}|\\|\d|(?:nan|infinity|true|false|null|undefined|symbol|math)|\`|\-|\+)+)"
    R"([)]*;?((?:\s|-|~|!|{}|\|\||\+)*.*(?:.*=.*))))";

Case make_case(const std::string& workload, size_t n) {
    const std::string count = "{" + std::to_string(n) + "}", xs(n, 'x');
    if (workload == "exponential") return {"(a?)" + count + "a" + count, std::string(n, 'a')};
    // The postmortem's own example: "x=" followed by many x. This one matches.
    if (workload == "cloudflare_core") return {".*(?:.*=.*)", "x=" + xs};
    // The full rule needs one of its special characters, here a quote, before the critical part.
    if (workload == "cloudflare_full") return {kCloudflareRule, "\"x=" + xs};
    // No '=' anywhere, so it can't match.
    if (workload == "cloudflare_nomatch") return {".*(?:.*=.*)", xs};
    // Many matches, and each has to look for a 'b' as far as the end. All of them are counted.
    if (workload == "count_all") return {"a.*b|a", std::string(n, 'a')};
    throw std::invalid_argument("unknown workload: " + workload);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "usage: pathological_runner WORKLOAD ENGINE N\n";
        return 2;
    }
    const std::string workload = argv[1];
    const Case c = make_case(workload, std::stoul(argv[3]));
    const bool counting = workload == "count_all";
    const size_t expected = counting ? c.text.size() : workload != "cloudflare_nomatch";

    using Clock = std::chrono::steady_clock;
    std::vector<int64_t> times;
    try {
        make_engine(argv[2], c.pattern);
    } catch (const std::exception& error) {
        std::cout << error.what() << '\n';
        return 5;
    }
    const auto begin = Clock::now();
    try {
        // Fast cases are repeated for 50 ms; the median is reported. Slow ones run once.
        do {
            const auto engine = make_engine(argv[2], c.pattern);
            const auto start = Clock::now();
            const size_t matches =
                counting ? engine->count_all(c.text) : size_t{engine->is_match(c.text)};
            times.push_back((Clock::now() - start).count());
            if (matches != expected) {
                std::cerr << "wrong answer\n";
                return 4;
            }
        } while (Clock::now() - begin < std::chrono::milliseconds(50) && times.size() < 10'000);
    } catch (const LimitHit& limit) {
        std::cout << limit.what() << '\n';
        return 3;
    }
    std::ranges::nth_element(times, times.begin() + static_cast<std::ptrdiff_t>(times.size() / 2));
    std::cout << times[times.size() / 2] << '\n';
}
