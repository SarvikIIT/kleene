// backtrack.h: a classic backtracking matcher, exponential in the worst case.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Backtracker].
// It exists for demos, for the linter, and as a second opinion in tests. See backtrack.cpp.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "kleene/regex.h"
#include "program.h"

namespace kleene {

// When to give up on a path that is going round an empty loop, as in (a*)*.
enum class EmptyLoops {
    // At any split that the path already passed at this position. This follows exactly the
    // paths that the Pike VM keeps, so the match and the captures are the same as RE2's.
    MatchLikeRe2,
    // Only at the end of a loop iteration that consumed nothing. PCRE, Perl and Python do it
    // this way. More paths survive, so captures can differ, but the cost is realistic:
    // (a*)*b is exponential in those engines, and with the first rule it would look harmless.
    CostLikePcre,
};

// Finds the leftmost-first match starting at or after start_pos. With `full_match`, the match
// must instead start at start_pos and end at the end of the text.
// On hitting step_limit it returns nullopt and sets stats.aborted.
std::optional<Slots> backtrack(const Program& program, std::string_view text, size_t start_pos,
                               bool full_match, uint64_t step_limit, debug::Stats& stats,
                               EmptyLoops empty_loops = EmptyLoops::MatchLikeRe2);

}  // namespace kleene
