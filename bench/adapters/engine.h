// engine.h: one interface over all the regex libraries in the benchmarks.
//
// Each adapter is a thin wrapper, so that every library is asked exactly the same questions
// in the way its own documentation recommends (compiled once, buffers reused).
#pragma once

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct RegexEngine {
    virtual ~RegexEngine() = default;
    // Is there a match anywhere in the text?
    virtual bool is_match(std::string_view text) = 0;
    // The number of non-overlapping matches. An empty match right after another isn't counted.
    virtual size_t count_all(std::string_view text) = 0;
    // Finds the first match with the bounds of every group, and returns the sum of all those
    // positions (0 without a match). The sum makes sure that the library really reports them,
    // and shows whether two libraries agree.
    virtual size_t captures(std::string_view) { throw std::logic_error("not benchmarked"); }
};

// Thrown when a library gives up because of its own resource limits.
struct LimitHit : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Compiles the pattern with the named library. See engine_names() for the names.
std::unique_ptr<RegexEngine> make_engine(const std::string& name, const std::string& pattern);
const std::vector<std::string>& engine_names();

// One factory per adapter file. The PCRE2 variants differ in their options.
std::unique_ptr<RegexEngine> make_std_regex(const std::string& pattern);
std::unique_ptr<RegexEngine> make_re2(const std::string& pattern);
std::unique_ptr<RegexEngine> make_pcre2(const std::string& pattern, bool jit, bool raise_limits);
std::unique_ptr<RegexEngine> make_kleene(const std::string& pattern);
std::unique_ptr<RegexEngine> make_kleene_pike(const std::string& pattern);
std::unique_ptr<RegexEngine> make_kleene_backtrack(const std::string& pattern);

// The loop behind count_all. find(text, start, begin, end) looks for the next match at or after
// start. The full text is always passed, so that '^' means the same thing in every library.
template <typename Find>
size_t count_with(std::string_view text, Find find) {
    size_t count = 0, pos = 0, begin = 0, end = 0;
    size_t last_end = static_cast<size_t>(-1);
    while (pos <= text.size() && find(text, pos, begin, end)) {
        const bool empty = begin == end;
        if (!(empty && begin == last_end)) ++count;
        last_end = end;
        pos = empty ? end + 1 : end;
    }
    return count;
}
