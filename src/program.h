// program.h: the compiled form of a pattern, a small instruction list.
//
// Pipeline: pattern -> Parser -> AST -> Compiler -> [Program] -> engines.
//
// A Program is an NFA written as code: each instruction is a state, and the index of an
// instruction in `insts` is its "pc". All three engines run this same Program. They differ
// only in how they explore it, which is the central point of the project.
//
// Reference: Cox, "Regular Expression Matching: the Virtual Machine Approach" (regexp2).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "kleene/regex.h"

namespace kleene {

enum class Op : uint8_t {
    Byte,             // consume one byte equal to `byte`, go to pc + 1
    Class,            // consume one byte in classes[cls], go to pc + 1
    Split,            // continue at both x and y; x is preferred
    Jmp,              // go to x
    Save,             // store the current position in `slot`, go to pc + 1
    AssertBegin,      // go to pc + 1 only at the start of the text
    AssertEnd,        // go to pc + 1 only at the end of the text
    WordBoundary,     // go to pc + 1 only between a word byte and something else
    NotWordBoundary,  // go to pc + 1 only where WordBoundary wouldn't
    Match,            // the pattern has matched
};

struct Inst {
    Op op;
    uint8_t byte = 0;
    uint32_t cls = 0;
    uint32_t x = 0, y = 0;
    uint32_t slot = 0;  // 2k is the start of group k, 2k + 1 is its end
};

struct Program {
    std::vector<Inst> insts;
    std::vector<ByteSet> classes;
    uint32_t start = 0;
    size_t num_slots = 0;         // 2 * (num_groups + 1)
    bool anchored_begin = false;  // every match must start at position 0
    std::string prefix;           // every match must start with these bytes; may be empty

    // Bytes that no instruction tells apart are in the same class: for "[a-z]+ing", '%' and '&'.
    // The DFAs have one column per class in their tables, instead of 256.
    std::array<uint8_t, 256> byte_class = {};
    size_t num_byte_classes = 1;
    bool has_word_boundary = false;  // is there a \b or \B?

    // One instruction per line, e.g. "2: split 3, 7". Tests compare against this format.
    std::string dump() const;
};

// Is exactly one of the bytes around `pos` a word byte? The text counts as surrounded by others.
inline bool at_word_boundary(std::string_view text, size_t pos) {
    const bool before = pos > 0 && is_word_byte(static_cast<uint8_t>(text[pos - 1]));
    const bool after = pos < text.size() && is_word_byte(static_cast<uint8_t>(text[pos]));
    return before != after;
}

// What an engine reports: one text position per slot. Groups that took no part stay kUnset.
using Slots = std::vector<size_t>;
inline constexpr size_t kUnset = static_cast<size_t>(-1);

// Converts slots to the public type (defined in regex.cpp).
Match to_match(const Slots& slots);

}  // namespace kleene
