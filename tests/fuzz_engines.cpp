// fuzz_engines.cpp: a libFuzzer target. All engines must agree on any pattern and any text.
//
// Usage: cmake --preset fuzz && cmake --build --preset fuzz
//        ./build/fuzz/fuzz_engines -max_total_time=60 -dict=tests/fuzz.dict CORPUS_DIR
//
// The differential test makes well-formed patterns and asks RE2. This one starts from raw bytes
// and lets libFuzzer mutate them towards new code paths, so it finds odd syntax and crashes.
// The reference here is the backtracker, an independent way of running the same program.
//
// Input format: the first byte is the length of the pattern, then come the pattern and the text.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "kleene/regex.h"

namespace {

void require(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "engines disagree: %s\n", what);
    std::abort();  // libFuzzer saves the input that led here
}

void check(const kleene::Regex& regex, std::string_view text) {
    namespace debug = kleene::debug;
    const std::optional<kleene::Match> pike = regex.search(text, kleene::Engine::PikeVM);
    require(regex.search(text) == pike, "search with the DFA in front, and the Pike VM");
    require(regex.is_match(text) == pike.has_value(), "the DFA and the Pike VM");
    require(debug::dfa_is_match(regex, text, 0, nullptr) == pike.has_value(), "DFA without cache");

    const std::vector<kleene::Match> all = regex.find_all(text);
    require(all.size() == regex.count_all(text), "find_all and count_all");
    require(debug::find_all(regex, text, debug::AllMatches::OneByOne, nullptr) == all,
            "find_all and one search per match");
    require(debug::find_all(regex, text, debug::AllMatches::TwoPasses, nullptr) == all,
            "find_all and two passes");
    require(pike ? !all.empty() && all[0] == *pike : all.empty(), "find_all and search");

    for (const bool whole_text : {false, true}) {
        debug::Stats stats;
        const auto slow = debug::backtrack_search(regex, text, whole_text, &stats, 20'000);
        if (stats.aborted) continue;  // too slow for a backtracker: nothing to compare with
        if (whole_text) {
            require(regex.full_match(text) == slow.has_value(), "full_match and the backtracker");
        } else {
            require(slow == pike, "the backtracker and the Pike VM");
        }
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) return 0;
    const std::string_view input(reinterpret_cast<const char*>(data + 1), size - 1);
    const size_t pattern_size = std::min<size_t>(data[0], input.size());
    try {
        const kleene::Regex regex(input.substr(0, pattern_size));
        check(regex, input.substr(pattern_size));
    } catch (const kleene::SyntaxError& error) {
        require(error.pos <= pattern_size, "the error position is inside the pattern");
    }
    return 0;
}
