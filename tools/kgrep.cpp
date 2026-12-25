// kgrep.cpp: a small grep-like command line tool built on kleene.
//
// Usage: kgrep PATTERN [FILE...]      (reads standard input if no file is given)
// Prints every line that contains a match, with the file name in front if there are several
// files. Like grep, it exits with 0 if a line matched, 1 if none did, and 2 on an error.
#include <fstream>
#include <iostream>
#include <string>

#include "kleene/regex.h"

namespace {

bool print_matching_lines(const kleene::Regex& regex, std::istream& in, const std::string& prefix) {
    bool found = false;
    std::string line;
    while (std::getline(in, line)) {
        if (!regex.is_match(line)) continue;
        found = true;
        std::cout << prefix << line << '\n';
    }
    return found;
}

int run(int argc, char** argv) {
    const kleene::Regex regex(argv[1]);
    if (argc == 2) return print_matching_lines(regex, std::cin, "") ? 0 : 1;

    bool found = false, failed = false;
    for (int i = 2; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        if (!file) {
            std::cerr << "kgrep: can't open " << argv[i] << '\n';
            failed = true;
            continue;
        }
        const std::string prefix = argc > 3 ? std::string(argv[i]) + ":" : "";
        if (print_matching_lines(regex, file, prefix)) found = true;
    }
    if (failed) return 2;
    return found ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: kgrep PATTERN [FILE...]\n";
        return 2;
    }
    try {
        return run(argc, argv);
    } catch (const kleene::SyntaxError& error) {
        std::cerr << "kgrep: bad pattern at offset " << error.pos << ": " << error.what() << '\n';
        return 2;
    }
}
