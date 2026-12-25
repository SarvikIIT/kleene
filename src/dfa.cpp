// dfa.cpp: subset construction, done lazily while matching.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> Program -> [Lazy DFA].
//
// The Pike VM recomputes the set of live threads for every byte. But the same sets keep coming
// back. Without captures, the next set depends only on the current set and the byte, so it can
// be computed once and remembered: each distinct set becomes a DFA state, and next[byte] says
// where to go. Once the states are built, matching costs one table lookup per byte.
//
// A full DFA can have 2^|program| states. Building only the states that the text reaches means
// at most one new state per byte. If there are still too many, the cache is cleared and the
// search goes on. If that happens too often, it gives up and the Pike VM takes over.
//
// The transition table has a column per byte class, not per byte: "[a-z]+ing" treats '%' and '&'
// alike, so they share one.
//
// Reference: Cox, "Regular Expression Matching in the Wild" (regexp3), and regexp1 ("Caching
// the NFA to build a DFA").
#include "dfa.h"

#include <algorithm>
#include <utility>

namespace kleene {
namespace {

// When to stop rebuilding and hand over to the Pike VM (the same idea as in RE2).
constexpr uint32_t kMaxClearsPerSearch = 5;
constexpr size_t kMinBytesPerState = 10;

}  // namespace

LazyDFA::LazyDFA(const Program& program, size_t byte_budget)
    : program_(program),
      byte_class_(program.byte_class),
      num_byte_classes_(program.num_byte_classes),
      byte_budget_(byte_budget),
      has_word_boundary_(program.has_word_boundary),
      visited_(program.insts.size()) {}

size_t LazyDFA::KeyHash::operator()(const Key& key) const {
    uint64_t hash =
        (key.at_pos0 ? 1u : 0u) + (key.fresh ? 2u : 0u) + (key.after_word_byte ? 4u : 0u);
    // FNV-1a, one pc at a time
    for (const uint32_t pc : key.pcs) hash = (hash ^ pc) * 0x100000001b3;
    return static_cast<size_t>(hash ^ (hash >> 32));
}

// Adds pc, and everything reachable from it without consuming a byte, to visited_.
void LazyDFA::follow(uint32_t pc, const Position& position) {
    stack_.push_back(pc);
    while (!stack_.empty()) {
        pc = stack_.back();
        stack_.pop_back();
        if (!visited_.insert(pc)) continue;
        const Inst& inst = program_.insts[pc];
        switch (inst.op) {
            case Op::Jmp:
                stack_.push_back(inst.x);
                break;
            case Op::Split:  // priority plays no part in a yes/no answer
                stack_.push_back(inst.y);
                stack_.push_back(inst.x);
                break;
            case Op::Save:  // there are no captures
                stack_.push_back(pc + 1);
                break;
            case Op::AssertBegin:
                if (position.at_begin) stack_.push_back(pc + 1);
                break;
            case Op::AssertEnd:
                if (position.at_end) stack_.push_back(pc + 1);
                break;
            case Op::WordBoundary:
                if (position.at_word_boundary == true) stack_.push_back(pc + 1);
                break;
            case Op::NotWordBoundary:
                if (position.at_word_boundary == false) stack_.push_back(pc + 1);
                break;
            case Op::Byte:
            case Op::Class:
            case Op::Match:
                break;
        }
    }
}

// The state's identity: the visited pcs that can still do something. Besides Byte, Class and
// Match these are AssertEnd and the word boundaries. Whether the text or a word ends here isn't
// known yet, so the thread has to wait there. Dropping it would mean that '$' never matches.
LazyDFA::Key LazyDFA::key_from_closure(bool at_pos0, bool fresh, bool after_word_byte) const {
    Key key{{}, at_pos0, fresh, after_word_byte};
    for (const uint32_t pc : visited_) {
        const Op op = program_.insts[pc].op;
        const bool only_passed_through =
            op == Op::Jmp || op == Op::Split || op == Op::Save || op == Op::AssertBegin;
        if (!only_passed_through) key.pcs.push_back(pc);
    }
    std::ranges::sort(key.pcs);  // the order of discovery doesn't matter, so remove it
    return key;
}

// Returns the id of the state with this key, creating it if necessary.
LazyDFA::StateId LazyDFA::intern(Key key) {
    const auto [entry, is_new] = ids_.try_emplace(std::move(key), 0);
    if (!is_new) return entry->second;
    const auto id = static_cast<StateId>(table_.size());
    entry->second = id;
    const Key& stored = entry->first;  // map entries don't move, so it's safe to point to them
    keys_.push_back(&stored);

    int32_t flags = stored.fresh ? kFresh : 0;
    if (stored.pcs.empty() && program_.anchored_begin) flags |= kIsDead;

    // Suppose the text ended here: let the waiting '$' threads through, and see if one of them
    // reaches Match. '^' may still pass after that if this is also position 0, as in "$^" on
    // an empty text. This is why at_pos0 is part of the key.
    visited_.clear();
    for (const uint32_t pc : stored.pcs) {
        if (program_.insts[pc].op == Op::Match) flags |= kIsMatch;
        follow(pc, {stored.at_pos0, /*at_end=*/true, /*at_word_boundary=*/stored.after_word_byte});
    }
    for (const uint32_t pc : visited_) {
        if (program_.insts[pc].op == Op::Match) flags |= kMatchesAtEnd;
    }

    table_.push_back(flags);
    table_.insert(table_.end(), num_byte_classes_, kUnknown);
    bytes_used_ += row_size() * sizeof(StateId) + sizeof(Key*) + sizeof(Key) +
                   stored.pcs.size() * sizeof(uint32_t);
    return id;
}

// Position 0 and later positions need different start states, because '^' passes only at 0.
LazyDFA::StateId LazyDFA::start_state(std::string_view text, size_t start_pos) {
    const bool at_pos0 = start_pos == 0;
    const bool after_word_byte =
        has_word_boundary_ && !at_pos0 && is_word_byte(static_cast<uint8_t>(text[start_pos - 1]));
    StateId& cached = start_[at_pos0 ? 0 : after_word_byte ? 2 : 1];
    if (cached == kUnknown) {
        visited_.clear();
        follow(program_.start, {at_pos0, false, std::nullopt});
        cached = intern(key_from_closure(at_pos0, /*fresh=*/true, after_word_byte));
    }
    return cached;
}

// Now that the next byte is known, so is whether there is a word boundary in front of it. Puts
// into ready_ what the threads waiting at a \b or \B lead to, along with all the others.
void LazyDFA::let_word_boundaries_through(const Key& key, uint8_t next_byte) {
    visited_.clear();
    const bool boundary = key.after_word_byte != is_word_byte(next_byte);
    for (const uint32_t pc : key.pcs) follow(pc, {key.at_pos0, /*at_end=*/false, boundary});
    ready_.assign(visited_.begin(), visited_.end());
}

// Computes one missing transition.
LazyDFA::StateId LazyDFA::step(StateId from, uint8_t byte) {
    const Position later{/*at_begin=*/false, /*at_end=*/false, /*at_word_boundary=*/std::nullopt};
    const Key& key = key_of(from);
    if (has_word_boundary_) {
        let_word_boundaries_through(key, byte);
    } else {
        ready_ = key.pcs;
    }
    visited_.clear();
    for (const uint32_t pc : ready_) {
        const Inst& inst = program_.insts[pc];
        const bool ok = (inst.op == Op::Byte && inst.byte == byte) ||
                        (inst.op == Op::Class && program_.classes[inst.cls][byte]);
        if (ok) follow(pc + 1, later);
        // Only a \b can lead to Match this late: "a\b" on "a " is sure of its match when it sees
        // the space. Keep the Match, so that the next state reports it.
        if (inst.op == Op::Match) follow(pc, later);
    }
    const bool fresh = visited_.size() == 0;  // no thread survived this byte
    // A match may also start at the next position. This makes the search unanchored.
    if (!program_.anchored_begin) follow(program_.start, later);

    const bool after_word_byte = has_word_boundary_ && is_word_byte(byte);
    const StateId to = intern(key_from_closure(/*at_pos0=*/false, fresh, after_word_byte));
    next(from, byte) = to;
    return to;
}

void LazyDFA::clear_cache() {
    table_.clear();
    keys_.clear();
    ids_.clear();
    start_ = {kUnknown, kUnknown, kUnknown};
    bytes_used_ = 0;
}

LazyDFA::Result LazyDFA::search(std::string_view text, size_t start_pos, size_t& earliest,
                                debug::Stats& stats) {
    const auto finish = [&](Result result, size_t pos) {
        stats.bytes_read += pos - start_pos;
        return result;
    };
    earliest = start_pos;
    if (program_.anchored_begin && start_pos > 0) return Result::NoMatch;
    uint32_t clears = 0;
    size_t last_clear_pos = start_pos;

    StateId id = start_state(text, start_pos);
    for (size_t pos = start_pos; pos < text.size(); ++pos) {
        const int32_t state = flags(id);
        if (state & kIsMatch) return finish(Result::Match, pos);
        if (state & kIsDead) return finish(Result::NoMatch, pos);
        if (state & kFresh) {
            // All attempts that began earlier have failed, so a match can only start from here
            // on. If it has to start with a known literal, skip ahead to the next place where
            // that occurs. The state stays the same: it is the one before any byte of a match.
            if (!program_.prefix.empty()) {
                pos = text.find(program_.prefix, pos);
                if (pos == std::string_view::npos) return finish(Result::NoMatch, text.size());
            }
            earliest = pos;
        }

        const auto byte = static_cast<uint8_t>(text[pos]);
        const StateId known = next(id, byte);
        if (known != kUnknown) {  // the fast path: one lookup per byte
            id = known;
            continue;
        }
        if (bytes_used_ > byte_budget_) {
            const size_t bytes_read = pos - last_clear_pos;
            const bool slow = bytes_read < kMinBytesPerState * keys_.size();
            if (++clears > kMaxClearsPerSearch && slow) {
                stats.dfa_fell_back_to_pike = true;
                earliest = start_pos;
                return finish(Result::GaveUp, pos);
            }
            ++stats.dfa_cache_clears;
            last_clear_pos = pos;
            const Key current = key_of(id);  // copy it: clearing destroys the original
            clear_cache();
            id = intern(current);
        }
        id = step(id, byte);
    }
    const bool matched = flags(id) & (kIsMatch | kMatchesAtEnd);
    return finish(matched ? Result::Match : Result::NoMatch, text.size());
}

}  // namespace kleene
