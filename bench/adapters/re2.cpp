// re2.cpp: adapter for RE2, in Latin-1 mode so that it works on bytes, like kleene.
#include <re2/re2.h>

#include "engine.h"

namespace {

RE2::Options latin1() {
    RE2::Options options;
    options.set_encoding(RE2::Options::EncodingLatin1);
    return options;
}

class Re2 : public RegexEngine {
public:
    explicit Re2(const std::string& pattern) : re_(pattern, latin1()) {
        if (!re_.ok()) throw std::invalid_argument("re2: " + re_.error());
    }

    bool is_match(std::string_view text) override {
        return re_.Match(text, 0, text.size(), RE2::UNANCHORED, nullptr, 0);
    }

    size_t count_all(std::string_view text) override {
        return count_with(text, [&](std::string_view s, size_t pos, size_t& begin, size_t& end) {
            absl::string_view whole;
            if (!re_.Match(s, pos, s.size(), RE2::UNANCHORED, &whole, 1)) return false;
            begin = static_cast<size_t>(whole.data() - s.data());
            end = begin + whole.size();
            return true;
        });
    }

    size_t captures(std::string_view text) override {
        if (!re_.Match(text, 0, text.size(), RE2::UNANCHORED, groups_.data(),
                       static_cast<int>(groups_.size()))) {
            return 0;
        }
        size_t sum = 0;
        for (const absl::string_view group : groups_) {
            if (!group.data()) continue;  // this group took no part
            const auto begin = static_cast<size_t>(group.data() - text.data());
            sum += begin + begin + group.size();
        }
        return sum;
    }

private:
    RE2 re_;
    std::vector<absl::string_view> groups_{static_cast<size_t>(re_.NumberOfCapturingGroups()) + 1};
};

}  // namespace

std::unique_ptr<RegexEngine> make_re2(const std::string& pattern) {
    return std::make_unique<Re2>(pattern);
}
