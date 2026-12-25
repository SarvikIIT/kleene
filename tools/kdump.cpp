// kdump.cpp: prints how kleene understands a pattern (study tool).
//
// Usage: kdump PATTERN
// It shows the output of the parser (the AST) and of the compiler (the program).
// On a syntax error it prints the message with a caret under the offending byte.
#include <iostream>
#include <string>

#include "compiler.h"
#include "kleene/regex.h"
#include "parser.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: kdump PATTERN\n";
        return 2;
    }
    const std::string pattern = argv[1];
    try {
        const kleene::ParseResult result = kleene::parse(pattern);
        std::cout << "AST (" << result.num_groups << " capturing groups)\n"
                  << kleene::to_tree(result.root);
        const kleene::Program program = kleene::compile(result.root, result.num_groups);
        std::cout << "\nProgram (" << program.insts.size() << " instructions"
                  << (program.anchored_begin ? ", anchored at the start" : "") << ")\n"
                  << program.dump();
    } catch (const kleene::SyntaxError& error) {
        std::cerr << "syntax error at offset " << error.pos << ": " << error.what() << "\n  "
                  << pattern << "\n  " << std::string(error.pos, ' ') << "^\n";
        return 1;
    }
    return 0;
}
