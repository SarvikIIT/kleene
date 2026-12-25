// parser.h: turns a pattern string into an AST.
//
// Pipeline: pattern -> [Parser] -> AST -> Compiler -> Program -> engines.
// See parser.cpp for the grammar and docs/02-parser.md for a walkthrough.
#pragma once

#include <string>
#include <string_view>

#include "ast.h"

namespace kleene {

struct ParseResult {
    Node root;
    int num_groups;  // capturing groups, not counting group 0 (the whole match)
};

// Throws SyntaxError if the pattern is malformed or uses an unsupported feature.
ParseResult parse(std::string_view pattern);

// Debug printers. to_string gives one line, e.g. cat('a' *(group1(alt('b' 'c'))) 'd').
// to_tree gives the same tree with one node per line, indented by depth.
std::string to_string(const Node& node);
std::string to_tree(const Node& node);

// Names for a byte and a byte set, as used by the printers: a, \n, \x00 and [a-z], [^\n].
std::string byte_name(int byte);
std::string class_name(ByteSet set);

}  // namespace kleene
