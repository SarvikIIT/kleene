// backtrack.cpp: runs a Program depth-first, the way PCRE, Perl and std::regex work.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Backtracker].
//
// It follows one path at a time. At a Split it takes the preferred target and leaves a note
// to come back for the other one. When the path fails, it returns to the most recent note.
// The same (pc, position) pair can be reached by many paths, and it is explored again each
// time, which makes the worst case exponential. The Pike VM runs the same Program without
// that problem.
//
// Reference: Cox, regexp2 ("A Backtracking Implementation" and "Submatch").
#include "backtrack.h"

#include <vector>

namespace kleene {
namespace {

class Backtracker {
public:
    Backtracker(const Program& program, std::string_view text, bool full_match, uint64_t step_limit,
                debug::Stats& stats, EmptyLoops empty_loops)
        : program_(program),
          text_(text),
          full_match_(full_match),
          step_limit_(step_limit),
          stats_(stats),
          empty_loops_(empty_loops),
          state_(program.num_slots + program.insts.size(), kUnset) {}

    // Is there a match that starts exactly at `start`? If so, slots() describes it.
    bool match_from(size_t start) {
        frames_.push_back({Frame::Branch, program_.start, start});
        while (!frames_.empty()) {
            const Frame frame = frames_.back();
            frames_.pop_back();
            if (frame.kind == Frame::Restore) {
                state_[frame.index] = frame.value;
            } else if (run(static_cast<uint32_t>(frame.index), frame.value)) {
                return true;
            }
            if (stats_.aborted) return false;
        }
        return false;
    }

    Slots slots() const {
        return Slots(state_.begin(),
                     state_.begin() + static_cast<std::ptrdiff_t>(program_.num_slots));
    }

private:
    // Work left for later, on an explicit stack: recursing instead would overflow the C++
    // stack on long texts, which is a well-known way to crash std::regex.
    struct Frame {
        enum Kind { Branch, Restore } kind;
        size_t index;  // Branch: the pc to resume at. Restore: the entry of state_ to undo.
        size_t value;  // Branch: the position.         Restore: its old value.
    };

    // Overwrites state_[index], and makes sure backtracking past this point undoes it.
    void set_undoable(size_t index, size_t value) {
        frames_.push_back({Frame::Restore, index, state_[index]});
        state_[index] = value;
    }

    // Follows one path from (pc, pos) until it matches (true) or fails (false).
    bool run(uint32_t pc, size_t pos) {
        while (true) {
            if (++stats_.steps > step_limit_) {
                stats_.aborted = true;
                return false;
            }
            const Inst& inst = program_.insts[pc];
            switch (inst.op) {
                case Op::Byte:
                case Op::Class: {
                    if (pos == text_.size()) return false;
                    const auto byte = static_cast<uint8_t>(text_[pos]);
                    const bool ok =
                        inst.op == Op::Byte ? byte == inst.byte : program_.classes[inst.cls][byte];
                    if (!ok) return false;
                    ++pos;
                    ++pc;
                    break;
                }
                case Op::Split: {
                    // Back at this split without having consumed anything: an empty loop like
                    // (a*)* would go round forever, so give up on this path.
                    //
                    // This is NOT memoization. It looks only at the current path, and is
                    // undone on backtracking. Remembering every (pc, pos) ever tried would
                    // make this engine linear, and there would be nothing left to demonstrate.
                    //
                    // A split that can jump backwards is the end of a loop (see compile_plus).
                    // Every empty loop passes one, so checking only those is enough to stop.
                    const bool ends_loop = inst.x <= pc || inst.y <= pc;
                    if (ends_loop || empty_loops_ == EmptyLoops::MatchLikeRe2) {
                        const size_t last_visit = program_.num_slots + pc;
                        if (state_[last_visit] == pos) return false;
                        set_undoable(last_visit, pos);
                    }
                    frames_.push_back({Frame::Branch, inst.y, pos});
                    pc = inst.x;
                    break;
                }
                case Op::Jmp:
                    pc = inst.x;
                    break;
                case Op::Save:
                    set_undoable(inst.slot, pos);
                    ++pc;
                    break;
                case Op::AssertBegin:
                    if (pos != 0) return false;
                    ++pc;
                    break;
                case Op::AssertEnd:
                    if (pos != text_.size()) return false;
                    ++pc;
                    break;
                case Op::WordBoundary:
                case Op::NotWordBoundary:
                    if (at_word_boundary(text_, pos) != (inst.op == Op::WordBoundary)) return false;
                    ++pc;
                    break;
                case Op::Match:
                    return !full_match_ || pos == text_.size();
            }
        }
    }

    const Program& program_;
    std::string_view text_;
    bool full_match_;
    uint64_t step_limit_;
    debug::Stats& stats_;
    EmptyLoops empty_loops_;

    // Everything about the current path that backtracking has to undo, in one array: first the
    // capture slots, then for each pc the position where this path last passed that Split.
    std::vector<size_t> state_;
    std::vector<Frame> frames_;
};

}  // namespace

std::optional<Slots> backtrack(const Program& program, std::string_view text, size_t start_pos,
                               bool full_match, uint64_t step_limit, debug::Stats& stats,
                               EmptyLoops empty_loops) {
    Backtracker backtracker(program, text, full_match, step_limit, stats, empty_loops);
    const bool only_one_start = full_match || program.anchored_begin;
    if (program.anchored_begin && start_pos > 0) return std::nullopt;
    for (size_t start = start_pos; start <= text.size(); ++start) {
        if (backtracker.match_from(start)) return backtracker.slots();
        if (stats.aborted || only_one_start) return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace kleene
