// dfa.h: answers "is there a match?" by building a DFA on the fly.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Lazy DFA].
// The fastest engine, but it can't report where a match is or what the groups captured.
// See dfa.cpp for the algorithm and docs/06-dfa.md for a walkthrough.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "kleene/regex.h"
#include "program.h"
#include "sparse_set.h"

namespace kleene {

inline constexpr size_t kDefaultDfaBudget = 8 * 1024 * 1024;  // bytes

// Keeps its states between searches, so later searches are faster. Not thread-safe.
class LazyDFA {
public:
    LazyDFA(const Program& program, size_t byte_budget);

    enum class Result { NoMatch, Match, GaveUp };

    // Is there a match that starts at or after start_pos? If so, `earliest` is a position before
    // which no match starts, so the Pike VM can begin there instead of at start_pos.
    // Returns GaveUp if the DFA keeps outgrowing its budget. The caller should then use the
    // Pike VM for the whole search.
    Result search(std::string_view text, size_t start_pos, size_t& earliest, debug::Stats& stats);

private:
    // A state is one row of table_, and its id is the index where the row begins:
    //     [ flags | next state for byte class 0 | for class 1 | ... ]
    // So a lookup is one addition. Numbering the states 0, 1, 2 would need a multiplication for
    // every byte of the text.
    using StateId = int32_t;
    static constexpr StateId kUnknown = -1;  // this transition hasn't been computed yet

    enum Flag : int32_t {
        kIsMatch = 1,       // a match has been found
        kIsDead = 2,        // no match is possible any more
        kFresh = 4,         // a copy of key.fresh
        kMatchesAtEnd = 8,  // there is a match if the text ends here
    };

    // What identifies a state: the set of NFA pcs, sorted, and three facts about the position.
    struct Key {
        std::vector<uint32_t> pcs;
        bool at_pos0;          // it is position 0, so '^' passes
        bool fresh;            // every live thread starts here: all older ones have died
        bool after_word_byte;  // for \b; always false if the pattern has no \b or \B
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key& key) const;
    };

    // What is known about a position while following threads there. The DFA has not seen the next
    // byte yet, so it often can't say whether the text ends or a word does.
    struct Position {
        bool at_begin;
        bool at_end;                           // false can also mean "not known yet"
        std::optional<bool> at_word_boundary;  // nullopt: not known yet
    };

    StateId start_state(std::string_view text, size_t start_pos);
    StateId step(StateId from, uint8_t byte);
    StateId intern(Key key);
    void follow(uint32_t pc, const Position& position);
    void let_word_boundaries_through(const Key& key, uint8_t next_byte);
    Key key_from_closure(bool at_pos0, bool fresh, bool after_word_byte) const;
    void clear_cache();

    // The transition out of `state` for this byte.
    StateId& next(StateId state, uint8_t byte) {
        return table_[static_cast<size_t>(state) + 1 + byte_class_[byte]];
    }
    int32_t flags(StateId state) const { return table_[static_cast<size_t>(state)]; }
    size_t row_size() const { return 1 + num_byte_classes_; }
    const Key& key_of(StateId state) const {
        return *keys_[static_cast<size_t>(state) / row_size()];
    }

    const Program& program_;

    // Copied from the program, because every byte of the text needs them.
    std::array<uint8_t, 256> byte_class_;
    size_t num_byte_classes_;

    size_t byte_budget_;
    size_t bytes_used_ = 0;
    std::vector<StateId> table_;
    std::vector<const Key*> keys_;  // one for each row, pointing into ids_
    std::unordered_map<Key, StateId, KeyHash> ids_;
    // The start states: [0] at position 0, [1] later, [2] later and after a word byte.
    std::array<StateId, 3> start_ = {kUnknown, kUnknown, kUnknown};
    bool has_word_boundary_;  // does the program contain \b or \B?

    // Scratch space for computing epsilon closures.
    SparseSet visited_;
    std::vector<uint32_t> stack_;
    std::vector<uint32_t> ready_;  // the pcs that step() advances
};

}  // namespace kleene
