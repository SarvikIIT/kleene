// re2_reference.h: asks RE2 the same questions as kleene, with answers in the same types.
//
// RE2 is set to Latin-1, meaning one byte is one character. By default it reads UTF-8, and
// then '.' or [^a] would disagree with kleene on every byte above 0x7f.
#pragma once

#include <re2/re2.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kleene/regex.h"

inline std::unique_ptr<RE2> make_re2(const std::string& pattern) {
    RE2::Options options;
    options.set_encoding(RE2::Options::EncodingLatin1);
    options.set_log_errors(false);
    return std::make_unique<RE2>(pattern, options);
}

inline std::optional<kleene::Match> re2_search(const RE2& re, const std::string& text,
                                               size_t start_pos = 0,
                                               RE2::Anchor anchor = RE2::UNANCHORED) {
    std::vector<absl::string_view> groups(static_cast<size_t>(re.NumberOfCapturingGroups()) + 1);
    if (!re.Match(text, start_pos, text.size(), anchor, groups.data(),
                  static_cast<int>(groups.size()))) {
        return std::nullopt;
    }
    kleene::Match match;
    for (const absl::string_view& group : groups) {
        if (group.data() == nullptr) {
            match.groups.push_back(std::nullopt);
            continue;
        }
        const auto begin = static_cast<size_t>(group.data() - text.data());
        match.groups.push_back(kleene::Span{begin, begin + group.size()});
    }
    match.whole = *match.groups[0];
    return match;
}

// The loop that RE2::GlobalReplace uses: an empty match directly after another is skipped.
inline std::vector<kleene::Match> re2_find_all(const RE2& re, const std::string& text) {
    std::vector<kleene::Match> matches;
    std::optional<size_t> last_end;
    size_t pos = 0;
    while (pos <= text.size()) {
        const std::optional<kleene::Match> match = re2_search(re, text, pos);
        if (!match) break;
        const kleene::Span whole = match->whole;
        const bool empty = whole.begin == whole.end;
        if (!(empty && whole.begin == last_end)) matches.push_back(*match);
        last_end = whole.end;
        pos = empty ? whole.end + 1 : whole.end;
    }
    return matches;
}
