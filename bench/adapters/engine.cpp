// engine.cpp: the list of engines, by the names used in the results.
#include "engine.h"

const std::vector<std::string>& engine_names() {
    static const std::vector<std::string> names = {
        "std::regex", "pcre2",  "pcre2-raised", "pcre2-jit",       "pcre2-jit-raised",
        "re2",        "kleene", "kleene-pike",  "kleene-backtrack"};
    return names;
}

std::unique_ptr<RegexEngine> make_engine(const std::string& name, const std::string& pattern) {
    if (name == "std::regex") return make_std_regex(pattern);
    if (name == "pcre2") return make_pcre2(pattern, false, false);
    if (name == "pcre2-raised") return make_pcre2(pattern, false, true);
    if (name == "pcre2-jit") return make_pcre2(pattern, true, false);
    if (name == "pcre2-jit-raised") return make_pcre2(pattern, true, true);
    if (name == "re2") return make_re2(pattern);
    if (name == "kleene") return make_kleene(pattern);
    if (name == "kleene-pike") return make_kleene_pike(pattern);
    if (name == "kleene-backtrack") return make_kleene_backtrack(pattern);
    throw std::invalid_argument("unknown engine: " + name);
}
