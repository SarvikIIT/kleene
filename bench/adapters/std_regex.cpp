// std_regex.cpp: adapter for std::regex (ECMAScript grammar, from the standard library).
#include <regex>

#include "engine.h"

namespace {

class StdRegex : public RegexEngine {
public:
    explicit StdRegex(const std::string& pattern) : regex_(pattern, std::regex::ECMAScript) {}

    bool is_match(std::string_view text) override {
        return guarded(
            [&] { return std::regex_search(text.data(), text.data() + text.size(), regex_); });
    }

    size_t count_all(std::string_view text) override {
        return count_with(text, [&](std::string_view s, size_t pos, size_t& begin, size_t& end) {
            // match_prev_avail: the text doesn't start here, so '^' must not match.
            const auto flags = pos == 0 ? std::regex_constants::match_default
                                        : std::regex_constants::match_prev_avail;
            const bool found = guarded([&] {
                return std::regex_search(s.data() + pos, s.data() + s.size(), match_, regex_,
                                         flags);
            });
            if (!found) return false;
            begin = static_cast<size_t>(match_[0].first - s.data());
            end = static_cast<size_t>(match_[0].second - s.data());
            return true;
        });
    }

    size_t captures(std::string_view text) override {
        const char* const start = text.data();
        if (!guarded(
                [&] { return std::regex_search(start, start + text.size(), match_, regex_); })) {
            return 0;
        }
        size_t sum = 0;
        for (const auto& group : match_) {
            if (group.matched) {
                sum += static_cast<size_t>((group.first - start) + (group.second - start));
            }
        }
        return sum;
    }

private:
    template <typename Search>
    static bool guarded(Search search) {
        try {
            return search();
        } catch (const std::regex_error& error) {  // error_complexity or error_stack
            throw LimitHit(error.what());
        }
    }

    std::regex regex_;
    std::cmatch match_;
};

}  // namespace

std::unique_ptr<RegexEngine> make_std_regex(const std::string& pattern) {
    return std::make_unique<StdRegex>(pattern);
}
