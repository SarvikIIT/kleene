// ast.h: the abstract syntax tree (AST), the parser's output and the compiler's input.
//
// Pipeline: pattern -> Parser -> [AST] -> Compiler -> Program -> engines.
//
// A pattern is a tree of Nodes. All node kinds share one struct with a `kind` tag, and each
// kind uses only the fields listed next to it. The alternative, std::variant, would make
// unused fields impossible, but every recursive function over the tree would then need a
// visitor. Here it is a plain switch, which is easier to read (see docs/decisions.md).
#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kleene {

using ByteSet = std::bitset<256>;  // one bit per byte value

// The bytes that \w accepts. \b looks for a change between these and all others.
constexpr bool is_word_byte(uint8_t b) {
    return (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || b == '_';
}
inline ByteSet word_bytes() {
    ByteSet set;
    for (size_t b = 0; b < 256; ++b) set.set(b, is_word_byte(static_cast<uint8_t>(b)));
    return set;
}

inline constexpr int kInfinity = -1;      // Node::max of an unbounded repeat
inline constexpr int kNonCapturing = -1;  // Node::group of (?:...)

enum class Kind {
    Literal,          // byte
    Class,            // set ('.' and \d etc. become a Class too)
    Concat,           // children, two or more
    Alternate,        // children, two or more; the leftmost is preferred
    Repeat,           // children[0], min, max, greedy
    Group,            // children[0], group
    AssertBegin,      // ^
    AssertEnd,        // $
    WordBoundary,     // \b
    NotWordBoundary,  // \B
    Empty,            // matches the empty string: "()", or the right side of "a|"
};

struct Node {
    Kind kind;
    size_t pos;      // byte offset in the pattern where this node starts
    size_t end = 0;  // Repeat only: the offset where it ends, so that the linter can quote it

    uint8_t byte = 0;
    ByteSet set = {};
    int min = 0;
    int max = 0;
    bool greedy = true;
    int group = kNonCapturing;
    std::vector<Node> children = {};
};

}  // namespace kleene
