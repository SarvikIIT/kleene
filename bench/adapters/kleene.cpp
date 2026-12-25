// kleene.cpp: adapters for kleene: its normal mode, the Pike VM alone, and the backtracker.
#include <cstdint>

#include "engine.h"
#include "kleene/regex.h"

namespace {

class Kleene : public RegexEngine {
public:
    explicit Kleene(const std::string& pattern) : regex_(pattern) {}
    bool is_match(std::string_view text) override { return regex_.is_match(text); }
    size_t count_all(std::string_view text) override { return regex_.count_all(text); }
    size_t captures(std::string_view text) override {
        size_t sum = 0;
        if (regex_.search(text, match_)) {
            for (const auto& group : match_.groups) {
                if (group) sum += group->begin + group->end;
            }
        }
        return sum;
    }

private:
    kleene::Regex regex_;
    kleene::Match match_;
};

// The last two are here for the demonstration on hard patterns, which only uses is_match.
class KleenePike : public RegexEngine {
public:
    explicit KleenePike(const std::string& pattern) : regex_(pattern) {}
    bool is_match(std::string_view text) override {
        return regex_.is_match(text, kleene::Engine::PikeVM);
    }
    size_t count_all(std::string_view) override { throw std::logic_error("not benchmarked"); }

private:
    kleene::Regex regex_;
};

class KleeneBacktrack : public RegexEngine {
public:
    explicit KleeneBacktrack(const std::string& pattern) : regex_(pattern) {}
    bool is_match(std::string_view text) override {
        return kleene::debug::backtrack_search(regex_, text, false, nullptr, UINT64_MAX)
            .has_value();
    }
    size_t count_all(std::string_view) override { throw std::logic_error("not benchmarked"); }

private:
    kleene::Regex regex_;
};

}  // namespace

std::unique_ptr<RegexEngine> make_kleene(const std::string& pattern) {
    return std::make_unique<Kleene>(pattern);
}
std::unique_ptr<RegexEngine> make_kleene_pike(const std::string& pattern) {
    return std::make_unique<KleenePike>(pattern);
}
std::unique_ptr<RegexEngine> make_kleene_backtrack(const std::string& pattern) {
    return std::make_unique<KleeneBacktrack>(pattern);
}
