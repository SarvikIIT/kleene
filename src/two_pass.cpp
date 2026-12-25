// two_pass.cpp: all matches in linear time, by reading the text backwards and then forwards.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Two passes].
//
// Why is finding all matches slow otherwise? Take a.*b|a on "aaaa". The first alternative is
// preferred, so each search has to read to the end of the text before it knows that there is no
// 'b', and may settle for one 'a'. The next search does it all again.
//
// What is missing is knowledge of the future. So get it first:
//   1. Backwards: for every position, compute the set of pcs from which a match can still be
//      reached. The set at one position follows from the set at the next one and the byte
//      between them, so the sets can be cached as the states of a DFA that runs backwards.
//   2. Forwards: start wherever program.start is in the set. At a Split, take the preferred
//      branch if it is in the set, otherwise the other one. That is exactly the path that a
//      backtracker would find in the end, without ever having to go back.
//
//   Time:  O(|program| * |text|) for all matches together.
//   Space: one state per position of a window of the text, and one set per window. See kBudget.
//
// Reference: Frisch and Cardelli, "Greedy Regular Expression Matching" (ICALP 2004).
#include "two_pass.h"

#include <algorithm>
#include <utility>

namespace kleene {
namespace {

// The states are dropped when they take more than this, but only between two windows, because
// the positions of a window refer to them. In the worst case every position has a state of its
// own, so for large programs the windows have to be smaller.
constexpr size_t kBudget = 8 * 1024 * 1024;  // bytes
constexpr size_t kMinWindow = 256, kMaxWindow = 64 * 1024;

size_t bytes_per_state(size_t row_size, size_t program_size) {
    constexpr size_t kBookkeeping = 100;  // a guess at what the map needs for each entry
    return row_size * sizeof(uint32_t) + program_size / 8 + kBookkeeping;
}

}  // namespace

TwoPass::TwoPass(const Program& program)
    : program_(program),
      came_from_(program.insts.size()),
      row_size_(1 + program.num_byte_classes * (program.has_word_boundary ? 2 : 1)),
      window_size_(std::clamp(kBudget / bytes_per_state(row_size_, program.insts.size()),
                              kMinWindow, kMaxWindow)),
      visited_(program.insts.size()) {
    for (uint32_t pc = 0; pc < program.insts.size(); ++pc) {
        const Inst& inst = program.insts[pc];
        switch (inst.op) {
            case Op::Byte:
            case Op::Class:
                consuming_.push_back(pc);
                break;
            case Op::Match:
                break;
            case Op::Split:
                came_from_[inst.x].push_back(pc);
                came_from_[inst.y].push_back(pc);
                break;
            case Op::Jmp:
                came_from_[inst.x].push_back(pc);
                break;
            case Op::Save:
            case Op::AssertBegin:
            case Op::AssertEnd:
            case Op::WordBoundary:
            case Op::NotWordBoundary:
                came_from_[pc + 1].push_back(pc);
                break;
        }
    }
}

// Which entry of a state's row leads to the state at `pos`? That depends on the byte at pos. With
// a \b in the pattern it also depends on the byte before: is there a word boundary between them?
size_t TwoPass::column(std::string_view text, size_t pos) const {
    size_t column = 1 + program_.byte_class[static_cast<uint8_t>(text[pos])];
    if (program_.has_word_boundary && is_word_byte(static_cast<uint8_t>(text[pos - 1]))) {
        column += program_.num_byte_classes;
    }
    return column;
}

TwoPass::StateId TwoPass::intern(LiveSet live) {
    const auto [entry, is_new] = ids_.try_emplace(std::move(live), 0);
    if (!is_new) return entry->second;
    const auto id = static_cast<StateId>(table_.size());
    entry->second = id;
    live_sets_.push_back(&entry->first);  // map entries don't move, so it's safe to point to them
    table_.push_back(entry->first[program_.start]);
    table_.insert(table_.end(), row_size_ - 1, kUnknown);
    return id;
}

// Computes the live set at `pos` from the one at pos + 1 (null at the end of the text).
TwoPass::StateId TwoPass::compute(size_t pos, const LiveSet* after, debug::Stats& stats) {
    LiveSet live(program_.insts.size());
    const auto add = [&](uint32_t pc) {
        if (live[pc]) return;
        live[pc] = true;
        stack_.push_back(pc);
        ++stats.steps;
    };
    // The instructions from which it takes no more than this one step.
    if (after) {
        const auto byte = static_cast<uint8_t>(text_[pos]);
        for (const uint32_t pc : consuming_) {
            const Inst& inst = program_.insts[pc];
            const bool ok =
                inst.op == Op::Byte ? byte == inst.byte : program_.classes[inst.cls][byte];
            if (ok && (*after)[pc + 1]) add(pc);
        }
        stats.steps += consuming_.size();
    }
    add(static_cast<uint32_t>(program_.insts.size() - 1));  // Match is always the last one

    // And everything that leads to them without consuming a byte.
    while (!stack_.empty()) {
        const uint32_t pc = stack_.back();
        stack_.pop_back();
        for (const uint32_t from : came_from_[pc]) {
            const Op op = program_.insts[from].op;
            const bool passes = op == Op::AssertBegin       ? pos == 0
                                : op == Op::AssertEnd       ? pos == text_.size()
                                : op == Op::WordBoundary    ? at_word_boundary(text_, pos)
                                : op == Op::NotWordBoundary ? !at_word_boundary(text_, pos)
                                                            : true;
            if (passes) add(from);
        }
    }
    return intern(std::move(live));
}

// Fills states_ for one window, from right to left. The set just behind the window must be known.
void TwoPass::load_window(size_t window, debug::Stats& stats) {
    const size_t begin = window_begin_ = from_ + window * window_size_;
    const size_t end = std::min(begin + window_size_, text_.size() + 1);  // one past the last

    const size_t state_bytes = bytes_per_state(row_size_, program_.insts.size());
    if (live_sets_.size() * state_bytes > kBudget) {
        ids_.clear();
        live_sets_.clear();
        table_.clear();
    }

    states_.resize(end - begin);
    size_t pos = end;
    StateId state = 0;
    if (end > text_.size()) {  // the last window: begin with the end of the text
        --pos;
        state = states_[pos - begin] = compute(pos, nullptr, stats);
    } else {
        state = intern(after_window_[window]);
    }
    while (pos > begin) {
        --pos;
        if (pos == 0) {  // only here can '^' pass, so this step isn't like the others
            state = compute(pos, live_sets_[state / row_size_], stats);
        } else {
            const StateId after = state;
            const size_t entry = after + column(text_, pos);
            state = table_[entry];
            if (state == kUnknown) {
                state = compute(pos, live_sets_[after / row_size_], stats);
                table_[entry] = state;
            }
        }
        states_[pos - begin] = state;
    }
    stats.bytes_read += end - begin;
}

void TwoPass::prepare(std::string_view text, size_t from, debug::Stats& stats) {
    text_ = text;
    from_ = from;
    const size_t num_windows = (text.size() - from) / window_size_ + 1;
    after_window_.resize(num_windows);
    for (size_t window = num_windows; window-- > 0;) {
        load_window(window, stats);
        if (window > 0) after_window_[window - 1] = *live_sets_[states_[0] / row_size_];
    }
}

const TwoPass::LiveSet& TwoPass::live_at(size_t pos, debug::Stats& stats) {
    // A position before the window makes the subtraction wrap round to a huge number.
    if (pos - window_begin_ >= states_.size()) load_window((pos - from_) / window_size_, stats);
    return *live_sets_[states_[pos - window_begin_] / row_size_];
}

// From pc, follows the preferred path among those that lead to a match, as far as the next
// instruction that consumes a byte (or Match). Writes the captures on the way.
//
// Looking only at live pcs, it nearly always goes straight there. The exception is a loop round
// something empty, as in (|a)*: a live pc can lead back to where the walk has already been. Then
// it has to take the next best branch, and undo the captures. The backtracker's and the Pike
// VM's rule is the same: no pc twice at one position.
uint32_t TwoPass::choose(uint32_t pc, size_t pos, Slots& slots, debug::Stats& stats) {
    const LiveSet& live = live_at(pos, stats);
    visited_.clear();
    frames_.clear();
    frames_.push_back({Frame::Explore, pc, 0});
    while (true) {  // it can't run out of frames, because pc is live
        const Frame frame = frames_.back();
        frames_.pop_back();
        if (frame.kind == Frame::Restore) {
            slots[frame.index] = frame.value;
            continue;
        }
        pc = frame.index;
        if (!live[pc] || !visited_.insert(pc)) continue;
        ++stats.steps;
        const Inst& inst = program_.insts[pc];
        switch (inst.op) {
            case Op::Byte:
            case Op::Class:
            case Op::Match:
                return pc;
            case Op::Jmp:
                frames_.push_back({Frame::Explore, inst.x, 0});
                break;
            case Op::Split:
                frames_.push_back({Frame::Explore, inst.y, 0});
                frames_.push_back({Frame::Explore, inst.x, 0});  // on top, so it goes first
                break;
            case Op::Save:
                frames_.push_back({Frame::Restore, inst.slot, slots[inst.slot]});
                frames_.push_back({Frame::Explore, pc + 1, 0});
                slots[inst.slot] = pos;
                break;
            case Op::AssertBegin:
            case Op::AssertEnd:
            case Op::WordBoundary:
            case Op::NotWordBoundary:  // it is live, so it passes here
                frames_.push_back({Frame::Explore, pc + 1, 0});
                break;
        }
    }
}

bool TwoPass::next(size_t pos, Slots& slots, debug::Stats& stats) {
    // The leftmost match begins at the first position where the program's start is live.
    while (true) {
        if (pos > text_.size()) return false;
        live_at(pos, stats);  // makes sure that the window is loaded
        const size_t end = window_begin_ + states_.size();
        while (pos < end && !table_[states_[pos - window_begin_]]) ++pos;
        if (pos < end) break;
    }
    slots.assign(program_.num_slots, kUnset);
    uint32_t pc = choose(program_.start, pos, slots, stats);
    while (program_.insts[pc].op != Op::Match) {
        ++pos;  // the walk only takes live instructions, so this one accepts the byte
        pc = choose(pc + 1, pos, slots, stats);
    }
    return true;
}

}  // namespace kleene
