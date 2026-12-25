// two_pass.h: finds ALL matches in linear time.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Two passes].
//
// The other engines find one match per search, and every search may read to the end of the text.
// With many matches that is quadratic. This one reads the text backwards first, and works out
// which instructions can still reach a match from each position. A walk forwards then never has
// to look ahead. See two_pass.cpp for the algorithm and docs/08-find-all.md for a walkthrough.
#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "kleene/regex.h"
#include "program.h"
#include "sparse_set.h"

namespace kleene {

class TwoPass {
public:
    explicit TwoPass(const Program& program);

    // The backward pass, over the text from `from` to the end. The text must stay alive.
    void prepare(std::string_view text, size_t from, debug::Stats& stats);

    // The forward walk: finds the leftmost-first match that starts at or after `pos`, which must
    // not be before `from`. Later calls must not go back to earlier positions of the text, or
    // they are slow.
    bool next(size_t pos, Slots& slots, debug::Stats& stats);

    // Can a thread that is at this pc and this position still reach a match?
    bool can_match(uint32_t pc, size_t pos, debug::Stats& stats) { return live_at(pos, stats)[pc]; }

private:
    // live[pc] says whether a match can still be reached from pc. One bit for each instruction.
    using LiveSet = std::vector<bool>;
    // As in the lazy DFA, every distinct set is a state, and a state is a row of table_:
    //     [ is program.start live? | the state one byte further left, for each column ]
    // Its id is the index where the row begins.
    using StateId = uint32_t;
    static constexpr StateId kUnknown = static_cast<StateId>(-1);

    size_t column(std::string_view text, size_t pos) const;
    StateId intern(LiveSet live);
    StateId compute(size_t pos, const LiveSet* after, debug::Stats& stats);
    void load_window(size_t window, debug::Stats& stats);
    const LiveSet& live_at(size_t pos, debug::Stats& stats);
    uint32_t choose(uint32_t pc, size_t pos, Slots& slots, debug::Stats& stats);

    const Program& program_;
    std::vector<uint32_t> consuming_;               // the pcs of all Byte and Class
    std::vector<std::vector<uint32_t>> came_from_;  // pc -> who leads here without a byte
    size_t row_size_;

    std::unordered_map<LiveSet, StateId> ids_;
    std::vector<const LiveSet*> live_sets_;  // one for each row, pointing into ids_
    std::vector<StateId> table_;

    // The text is handled in windows, so that only one of them needs a state for each position.
    std::string_view text_;
    size_t from_ = 0;
    size_t window_size_;
    size_t window_begin_ = 0;            // the first position of the loaded window
    std::vector<StateId> states_;        // for each position of the loaded window
    std::vector<LiveSet> after_window_;  // for each window: the live set just behind it

    // Scratch space.
    std::vector<uint32_t> stack_;
    struct Frame {
        enum Kind { Explore, Restore } kind;
        uint32_t index;  // Explore: the pc.  Restore: the slot.
        size_t value;    // Restore: the slot's old value.
    };
    std::vector<Frame> frames_;
    SparseSet visited_;
};

}  // namespace kleene
