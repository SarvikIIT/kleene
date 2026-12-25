// pikevm.cpp: Pike's algorithm. All threads advance over the text together, byte by byte.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Pike VM].
//
// A thread is a pc plus its own copy of the captures. Where the backtracker explores one path
// to the end before trying the next, this engine runs all paths side by side. If two threads
// reach the same pc at the same position, their futures are identical, so only the first
// (higher-priority) one is kept. So at most |program| threads exist per position:
//
//   Time:  O(|program| * |text|), times the number of slots where captures are copied.
//   Space: O(|program| * num_slots). It does not depend on the text.
//
// Reference: Cox, regexp2 ("Pike's Implementation" and "Ambiguous Submatching").
#include "pikevm.h"

#include <algorithm>
#include <utility>

namespace kleene {

PikeVM::PikeVM(const Program& program)
    : program_(program),
      current_{{}, {}, SparseSet(program.insts.size())},
      next_{{}, {}, SparseSet(program.insts.size())},
      caps_(program.num_slots, kUnset) {}

// Adds a thread at pc, with the captures in caps_. Instructions that consume nothing are
// followed right away, so the list ends up holding only threads that are waiting for a byte,
// or that have matched.
//
// Every pc passed on the way goes into `visited`, not just the stored ones. This rule does two
// jobs. It makes the engine linear, because each pc is handled at most once per position. And
// it stops empty loops like (a*)*, which would otherwise be followed forever right here.
void PikeVM::add_thread(ThreadList& list, uint32_t pc, std::string_view text, size_t pos,
                        debug::Stats& stats) {
    stack_.push_back({Frame::Explore, pc, 0});
    while (!stack_.empty()) {
        const Frame frame = stack_.back();
        stack_.pop_back();
        if (frame.kind == Frame::Restore) {
            caps_[frame.index] = frame.value;
            continue;
        }
        pc = frame.index;
        if (!list.visited.insert(pc)) continue;
        ++stats.steps;

        const Inst& inst = program_.insts[pc];
        switch (inst.op) {
            case Op::Jmp:
                stack_.push_back({Frame::Explore, inst.x, 0});
                break;
            case Op::Split:
                // Last in, first out: x goes on top, so everything reachable from x enters
                // the list before anything from y. The order of the list is the priority.
                stack_.push_back({Frame::Explore, inst.y, 0});
                stack_.push_back({Frame::Explore, inst.x, 0});
                break;
            case Op::Save:
                // The Restore lies below, so it runs once everything after this Save is done.
                // A branch waiting further down then sees the captures as they were.
                stack_.push_back({Frame::Restore, inst.slot, caps_[inst.slot]});
                stack_.push_back({Frame::Explore, pc + 1, 0});
                caps_[inst.slot] = pos;
                break;
            case Op::AssertBegin:
                if (pos == 0) stack_.push_back({Frame::Explore, pc + 1, 0});
                break;
            case Op::AssertEnd:
                if (pos == text.size()) stack_.push_back({Frame::Explore, pc + 1, 0});
                break;
            case Op::WordBoundary:
                if (at_word_boundary(text, pos)) stack_.push_back({Frame::Explore, pc + 1, 0});
                break;
            case Op::NotWordBoundary:
                if (!at_word_boundary(text, pos)) stack_.push_back({Frame::Explore, pc + 1, 0});
                break;
            case Op::Byte:
            case Op::Class:
            case Op::Match:
                list.pcs.push_back(pc);
                list.caps.insert(list.caps.end(), caps_.begin(), caps_.end());
                break;
        }
    }
}

bool PikeVM::search(std::string_view text, size_t start_pos, Slots& slots, debug::Stats& stats) {
    if (program_.anchored_begin && start_pos > 0) return false;
    const size_t num_slots = program_.num_slots;
    bool matched = false;

    current_.clear();
    std::ranges::fill(caps_, kUnset);
    add_thread(current_, program_.start, text, start_pos, stats);

    // pos runs up to and including text.size(): no byte is left there, but a thread may
    // still be at Match.
    size_t pos = start_pos;
    for (;; ++pos) {
        next_.clear();
        for (size_t i = 0; i < current_.pcs.size(); ++i) {
            ++stats.steps;
            const uint32_t pc = current_.pcs[i];
            const Inst& inst = program_.insts[pc];
            const auto caps = current_.caps.begin() + static_cast<std::ptrdiff_t>(i * num_slots);
            if (inst.op == Op::Match) {
                // Better than any match found earlier, since only threads with a higher
                // priority than that match are still alive. Threads after this one have a
                // lower priority, so drop them. This is what makes it leftmost-first.
                slots.assign(caps, caps + static_cast<std::ptrdiff_t>(num_slots));
                matched = true;
                break;
            }
            if (pos == text.size()) continue;
            const auto byte = static_cast<uint8_t>(text[pos]);
            const bool ok =
                inst.op == Op::Byte ? byte == inst.byte : program_.classes[inst.cls][byte];
            if (!ok) continue;
            std::copy_n(caps, num_slots, caps_.begin());
            add_thread(next_, pc + 1, text, pos + 1, stats);
        }
        if (pos == text.size()) break;

        // Also try a match that starts at the next position. It is added last, because an
        // earlier start always has priority, and to the same `visited` set, so it can't
        // duplicate an older thread. After a match, no later start could win.
        if (!matched && !program_.anchored_begin) {
            std::ranges::fill(caps_, kUnset);
            add_thread(next_, program_.start, text, pos + 1, stats);
        }
        std::swap(current_, next_);
        if (current_.pcs.empty() && (matched || program_.anchored_begin)) break;
    }
    stats.bytes_read += pos - start_pos;
    return matched;
}

}  // namespace kleene
