// pikevm.h: runs a Program in lockstep, in linear time, with captures.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Pike VM].
// See pikevm.cpp for the algorithm and docs/05-pikevm.md for a full trace.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "kleene/regex.h"
#include "program.h"
#include "sparse_set.h"

namespace kleene {

// Owns the working memory, so that repeated searches (find_all) don't allocate each time.
class PikeVM {
public:
    explicit PikeVM(const Program& program);

    // Finds the leftmost-first match starting at or after start_pos. `slots` is written only
    // if there is a match.
    bool search(std::string_view text, size_t start_pos, Slots& slots, debug::Stats& stats);

private:
    // The threads waiting at one text position, highest priority first.
    struct ThreadList {
        std::vector<uint32_t> pcs;  // only Byte, Class and Match instructions
        std::vector<size_t> caps;   // num_slots entries for each thread, back to back
        SparseSet visited;          // every pc reached at this position, stored or not

        void clear() {
            pcs.clear();
            caps.clear();
            visited.clear();
        }
    };

    // Work left for later inside add_thread: explore a pc, or undo a capture.
    struct Frame {
        enum Kind { Explore, Restore } kind;
        uint32_t index;  // Explore: the pc.  Restore: the slot.
        size_t value;    // Restore: the slot's old value.
    };

    void add_thread(ThreadList& list, uint32_t pc, std::string_view text, size_t pos,
                    debug::Stats& stats);

    const Program& program_;
    ThreadList current_, next_;
    std::vector<Frame> stack_;
    Slots caps_;  // the captures of the thread being added
};

}  // namespace kleene
