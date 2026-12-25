// regex.cpp: implementation of the public API (include/kleene/regex.h).
//
// This file is glue. It owns no algorithm: it connects the parser, the compiler and the
// engines, and picks which engine runs. The interesting code lives in the files it calls.
//
// Engine::Auto is simple. The lazy DFA answers "is there a match?". Only if the answer is yes,
// and the caller wants to know where, does the slower Pike VM run as well.
#include "kleene/regex.h"

#include <utility>

#include "backtrack.h"
#include "compiler.h"
#include "dfa.h"
#include "parser.h"
#include "pikevm.h"
#include "program.h"
#include "workspace.h"

namespace kleene {

SyntaxError::SyntaxError(std::string msg, size_t position)
    : std::runtime_error(std::move(msg)), pos(position) {}

namespace {

constexpr uint64_t kBacktrackStepLimit = 100'000'000;

// The pattern wrapped as ^(?:pattern)$. Searching with this is how full_match works. Searching
// with the plain pattern and then checking the bounds would be wrong: for "a|ab" on "ab" the
// search prefers "a". Here that branch dies at the '$', and "ab" is found.
Node wrap_for_full_match(Node root) {
    Node wrapped{Kind::Concat, 0};
    wrapped.children.push_back(Node{Kind::AssertBegin, 0});
    wrapped.children.push_back(std::move(root));
    wrapped.children.push_back(Node{Kind::AssertEnd, 0});
    return wrapped;
}

}  // namespace

struct Regex::Impl {
    int num_groups;
    Program program;
    Program full_match_program;
    mutable WorkspacePool workspaces;  // the only part that changes after construction

    Impl(int groups, Program plain, Program full)
        : num_groups(groups),
          program(std::move(plain)),
          full_match_program(std::move(full)),
          workspaces(program, full_match_program) {}
};

// Fills in `match`, reusing the memory it already has.
static void write_match(const Slots& slots, Match& match) {
    match.whole = {slots[0], slots[1]};
    match.groups.clear();
    for (size_t i = 0; i < slots.size(); i += 2) {
        const bool set = slots[i] != kUnset && slots[i + 1] != kUnset;
        match.groups.push_back(set ? std::optional(Span{slots[i], slots[i + 1]}) : std::nullopt);
    }
}

// Is there a match at or after start_pos? Linear time, whichever engine ends up doing it.
// If so, no match starts before `earliest`.
static bool matches(Workspace& workspace, std::string_view text, size_t start_pos, size_t& earliest,
                    debug::Stats& stats) {
    const LazyDFA::Result result = workspace.dfa.search(text, start_pos, earliest, stats);
    if (result != LazyDFA::Result::GaveUp) return result == LazyDFA::Result::Match;
    return workspace.vm.search(text, start_pos, workspace.slots, stats);
}

// The first match at or after start_pos goes into workspace.slots.
//
// Upgrade path: the DFA only says that there is a match and roughly where, and the Pike VM then
// finds it. RE2 runs a second DFA backwards to find exactly where the match begins, and needs its
// slower engines only for captures.
static bool find_first(Workspace& workspace, std::string_view text, size_t start_pos,
                       debug::Stats& stats) {
    size_t earliest = 0;
    return matches(workspace, text, start_pos, earliest, stats) &&
           workspace.vm.search(text, earliest, workspace.slots, stats);
}

Regex::Regex(std::string_view pattern) {
    ParseResult parsed = parse(pattern);
    const int groups = parsed.num_groups;
    Program program = compile(parsed.root, groups);
    Program full = compile(wrap_for_full_match(std::move(parsed.root)), groups);
    impl_ = std::make_shared<Impl>(groups, std::move(program), std::move(full));
}

bool Regex::is_match(std::string_view text, Engine engine) const {
    if (engine == Engine::PikeVM || engine == Engine::Backtrack) {
        return search(text, engine).has_value();
    }
    return impl_->workspaces.with([&](Workspace& workspace) {
        size_t earliest = 0;
        debug::Stats stats;
        return matches(workspace, text, 0, earliest, stats);
    });
}

bool Regex::full_match(std::string_view text) const {
    return impl_->workspaces.with([&](Workspace& workspace) {
        debug::Stats stats;
        return workspace.full_match_vm.search(text, 0, workspace.slots, stats);
    });
}

std::optional<Match> Regex::search(std::string_view text, Engine engine) const {
    if (engine == Engine::DFA) {
        throw std::invalid_argument("the DFA engine answers is_match only");
    }
    if (engine == Engine::Backtrack) {
        debug::Stats stats;
        std::optional<Match> match =
            debug::backtrack_search(*this, text, false, &stats, kBacktrackStepLimit);
        if (stats.aborted) throw StepLimitExceeded("the backtracker exceeded its step limit");
        return match;
    }
    return impl_->workspaces.with([&](Workspace& workspace) {
        debug::Stats stats;
        const bool found = engine == Engine::PikeVM
                               ? workspace.vm.search(text, 0, workspace.slots, stats)
                               : find_first(workspace, text, 0, stats);
        return found ? std::optional(to_match(workspace.slots)) : std::nullopt;
    });
}

bool Regex::search(std::string_view text, Match& match) const {
    return impl_->workspaces.with([&](Workspace& workspace) {
        debug::Stats stats;
        if (!find_first(workspace, text, 0, stats)) return false;
        write_match(workspace.slots, match);
        return true;
    });
}

// Calls on_match(slots) for each match, left to right. It always passes the full text plus a
// start position, never a slice, because in a slice '^' would match at the wrong places.
//
// One search per match is the fastest way for ordinary patterns, but quadratic in the worst case.
// So it counts the bytes that the searches read. Ordinary patterns read the text once or twice.
// After kMaxReads times the text, the two-pass method takes over for the rest. What was read by
// then is at most a constant times the text, so everything together is linear.
template <typename OnMatch>
static void for_each_match(const Program& program, Workspace& workspace, std::string_view text,
                           debug::AllMatches method, debug::Stats& stats, OnMatch on_match) {
    constexpr uint64_t kMaxReads = 4;
    const uint64_t read_limit = method == debug::AllMatches::OneByOne ? UINT64_MAX
                                : method == debug::AllMatches::TwoPasses
                                    ? 0
                                    : kMaxReads * (text.size() + 1);
    const uint64_t read_before = stats.bytes_read;
    bool two_passes = false;
    size_t last_end = kUnset;
    size_t pos = 0;
    while (pos <= text.size()) {
        if (!two_passes && stats.bytes_read - read_before >= read_limit) {
            two_passes = stats.used_two_passes = true;
            if (!workspace.two_pass) workspace.two_pass.emplace(program);
            workspace.two_pass->prepare(text, pos, stats);
        }
        const bool found = two_passes ? workspace.two_pass->next(pos, workspace.slots, stats)
                                      : find_first(workspace, text, pos, stats);
        if (!found) return;
        const size_t begin = workspace.slots[0], end = workspace.slots[1];
        const bool empty = begin == end;
        if (!(empty && begin == last_end)) on_match(workspace.slots);
        last_end = end;
        pos = empty ? end + 1 : end;  // always move on after an empty match
    }
}

std::vector<Match> Regex::find_all(std::string_view text) const {
    return debug::find_all(*this, text, debug::AllMatches::Auto, nullptr);
}

size_t Regex::count_all(std::string_view text) const {
    size_t count = 0;
    impl_->workspaces.with([&](Workspace& workspace) {
        debug::Stats stats;
        for_each_match(impl_->program, workspace, text, debug::AllMatches::Auto, stats,
                       [&](const Slots&) { ++count; });
    });
    return count;
}

size_t Regex::num_groups() const {
    return static_cast<size_t>(impl_->num_groups);
}

std::string Regex::dump_program() const {
    return impl_->program.dump();
}

Match to_match(const Slots& slots) {
    Match match;
    match.groups.reserve(slots.size() / 2);
    write_match(slots, match);
    return match;
}

namespace debug {

std::optional<Match> backtrack_search(const Regex& regex, std::string_view text, bool anchored,
                                      Stats* stats, uint64_t step_limit) {
    Stats unused;
    const std::optional<Slots> slots =
        backtrack(regex.impl().program, text, 0, anchored, step_limit, stats ? *stats : unused);
    return slots ? std::optional(to_match(*slots)) : std::nullopt;
}

std::optional<Match> pike_search(const Regex& regex, std::string_view text, Stats* stats) {
    Stats unused;
    Slots slots;
    PikeVM vm(regex.impl().program);
    const bool matched = vm.search(text, 0, slots, stats ? *stats : unused);
    return matched ? std::optional(to_match(slots)) : std::nullopt;
}

bool dfa_is_match(const Regex& regex, std::string_view text, size_t byte_budget, Stats* stats) {
    Stats unused;
    Stats& used = stats ? *stats : unused;
    const Program& program = regex.impl().program;
    size_t earliest = 0;
    const LazyDFA::Result result = LazyDFA(program, byte_budget).search(text, 0, earliest, used);
    if (result != LazyDFA::Result::GaveUp) return result == LazyDFA::Result::Match;
    Slots slots;
    return PikeVM(program).search(text, 0, slots, used);
}

std::vector<Match> find_all(const Regex& regex, std::string_view text, AllMatches method,
                            Stats* stats) {
    Stats unused;
    std::vector<Match> matches;
    regex.impl().workspaces.with([&](Workspace& workspace) {
        for_each_match(regex.impl().program, workspace, text, method, stats ? *stats : unused,
                       [&](const Slots& slots) { matches.push_back(to_match(slots)); });
    });
    return matches;
}

}  // namespace debug
}  // namespace kleene
