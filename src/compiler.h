// compiler.h: turns an AST into a Program (Thompson's construction).
//
// Pipeline: pattern -> Parser -> AST -> [Compiler] -> Program -> engines.
// See compiler.cpp for the rules and docs/03-compiler.md for pictures of each one.
#pragma once

#include <cstddef>

#include "ast.h"
#include "program.h"

namespace kleene {

inline constexpr size_t kMaxProgramSize = 100'000;  // instructions

// Throws SyntaxError if the program would need more than max_size instructions.
Program compile(const Node& root, int num_groups, size_t max_size = kMaxProgramSize);

// Can this node match the empty string? (Exposed for tests.)
bool nullable(const Node& node);

}  // namespace kleene
