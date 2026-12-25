// regex.h: the public API of kleene.
//
// This is the only header a user of the library includes. Everything in src/ is internal.
// The pipeline behind it is: pattern -> Parser -> AST -> Compiler -> Program -> an engine.
//
// Matching is leftmost-first, as in Perl, PCRE and RE2: the match that starts earliest wins,
// and among those, the one that a backtracking engine would find first.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kleene {

// Thrown for every pattern kleene can't accept, whether malformed or deliberately unsupported.
struct SyntaxError : std::runtime_error {
    size_t pos;  // byte offset in the pattern where the problem is
    SyntaxError(std::string msg, size_t pos);
};

struct Span {
    size_t begin, end;  // half-open: [begin, end)
    bool operator==(const Span&) const = default;
};

struct Match {
    Span whole;
    // groups[0] is the whole match. A group that took no part in the match is nullopt.
    std::vector<std::optional<Span>> groups;
    bool operator==(const Match&) const = default;
};

enum class Engine {
    Auto,       // let kleene choose; always linear time
    PikeVM,     // linear time, with captures
    DFA,        // linear time and fast, but it can only answer is_match
    Backtrack,  // exponential in the worst case: for demos and tests only
};

// Thrown when Engine::Backtrack gives up. Returning "no match" instead would be a lie.
struct StepLimitExceeded : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A compiled pattern. Threads can share one, without slowing each other down: each uses its own
// working memory, which the Regex keeps for later searches (up to 32 sets of it).
//
// Everything takes O(|pattern| * |text|) time, whatever the input. That includes find_all and
// count_all: they run one search per match, but if those read the text too many times over, they
// change to a method that finds all remaining matches in two passes.
class Regex {
public:
    explicit Regex(std::string_view pattern);  // throws SyntaxError

    // Does the pattern match anywhere in the text?
    bool is_match(std::string_view text, Engine engine = Engine::Auto) const;
    // Does it match the whole text, from start to end?
    bool full_match(std::string_view text) const;
    // The leftmost-first match, with captures. Throws std::invalid_argument for Engine::DFA.
    std::optional<Match> search(std::string_view text, Engine engine = Engine::Auto) const;
    // The same, but writes the match into an existing Match, and returns whether there was one.
    // If `match` is reused from call to call, repeated searches don't allocate any memory.
    bool search(std::string_view text, Match& match) const;
    // All non-overlapping matches, left to right. An empty match directly after another match
    // is skipped, as in RE2: "a*" on "a" gives [0,1) only.
    std::vector<Match> find_all(std::string_view text) const;
    // The number of matches find_all would return, without building them.
    size_t count_all(std::string_view text) const;

    size_t num_groups() const;         // not counting group 0
    std::string dump_program() const;  // the compiled instructions, for study

    struct Impl;  // internal: defined in src/, so that this header needs no internal types
    const Impl& impl() const { return *impl_; }

private:
    std::shared_ptr<Impl> impl_;  // never changes after construction, so copies can share it
};

// Instrumentation for tests, benchmarks and the linter. Not meant for normal use.
namespace debug {

struct Stats {
    uint64_t steps = 0;       // instructions executed
    uint64_t bytes_read = 0;  // positions of the text visited, counted again on every visit
    bool aborted = false;     // the backtracker hit its step limit
    uint32_t dfa_cache_clears = 0;
    bool dfa_fell_back_to_pike = false;
    bool used_two_passes = false;  // find_all changed to the method for hard cases
};

// Runs the backtracker. With `anchored`, the match must cover the whole text.
// If the step limit is hit, it returns nullopt and sets stats->aborted.
std::optional<Match> backtrack_search(const Regex& regex, std::string_view text, bool anchored,
                                      Stats* stats, uint64_t step_limit);

// Runs the Pike VM.
std::optional<Match> pike_search(const Regex& regex, std::string_view text, Stats* stats);

// Runs a fresh lazy DFA with the given cache budget (falling back to the Pike VM if needed).
bool dfa_is_match(const Regex& regex, std::string_view text, size_t byte_budget, Stats* stats);

// find_all with a fixed method: one search per match (quadratic in the worst case), two passes
// from the start, or what Regex::find_all does.
enum class AllMatches { OneByOne, TwoPasses, Auto };
std::vector<Match> find_all(const Regex& regex, std::string_view text, AllMatches method,
                            Stats* stats);

}  // namespace debug
}  // namespace kleene
