// lint.cpp: the ReDoS linter. It attacks a pattern and measures what happens.
//
// Pipeline: pattern -> Parser -> AST -> [Linter] -> Backtracker, on generated texts.
//
// The dangerous patterns are those where a loop can consume the same text in many ways, and
// something after it makes the match fail. So for each unbounded repeat, build the text
//     prefix (gets to the loop) + pump * k (goes round it k times) + suffix (makes it fail)
// and count the backtracker's steps while k doubles. How the count grows gives the verdict.
//
// This is a measurement, not a proof: "linear" means that no attack was found.
// kleene's own engines are always linear. The linter is for users of PCRE, std::regex, Python
// or JavaScript.
#include "lint.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "backtrack.h"
#include "compiler.h"
#include "kleene/regex.h"
#include "parser.h"

namespace kleene {
namespace {

constexpr int kPumps[] = {4, 8, 16, 32, 64};
constexpr uint64_t kScreeningLimit = 1'000'000;  // steps, for a first look at each attack
constexpr uint64_t kExpensive = 1'000'000;       // steps, on a short text
constexpr double kMaxLinearDegree = 1.3;
constexpr double kMinExponentialGrowth = 1.6;

// ---- What a node can consume ----

ByteSet bytes_in(const Node& node) {
    ByteSet out = node.set;
    if (node.kind == Kind::Literal) out.set(node.byte);
    for (const Node& child : node.children) out |= bytes_in(child);
    return out;
}

// A short text that the node matches. It uses the byte `favorite` wherever a class allows it.
// With `take_optional`, parts that may be skipped are taken once.
std::string sample(const Node& node, uint8_t favorite, bool take_optional) {
    switch (node.kind) {
        case Kind::Literal:
            return std::string(1, static_cast<char>(node.byte));
        case Kind::Class: {
            if (node.set[favorite]) return std::string(1, static_cast<char>(favorite));
            for (int b = 0; b < 256; ++b) {
                const int printable_first = (b + ' ') % 256;
                if (node.set[static_cast<size_t>(printable_first)]) {
                    return std::string(1, static_cast<char>(printable_first));
                }
            }
            return "";
        }
        case Kind::Concat: {
            std::string out;
            for (const Node& child : node.children) out += sample(child, favorite, take_optional);
            return out;
        }
        case Kind::Alternate: {
            // Prefer a branch that contains the favorite byte, then the shortest.
            std::string best;
            bool have_best = false;
            const auto rank = [favorite](const std::string& s) {
                const bool lacks = s.find(static_cast<char>(favorite)) == std::string::npos;
                return std::pair(lacks, s.size());
            };
            for (const Node& child : node.children) {
                std::string option = sample(child, favorite, take_optional);
                if (have_best && rank(option) >= rank(best)) continue;
                best = std::move(option);
                have_best = true;
            }
            return best;
        }
        case Kind::Repeat: {
            const int copies = node.min == 0 && take_optional && node.max != 0 ? 1 : node.min;
            const std::string once = sample(node.children[0], favorite, take_optional);
            std::string out;
            for (int i = 0; i < copies; ++i) out += once;
            return out;
        }
        case Kind::Group:
            return sample(node.children[0], favorite, take_optional);
        case Kind::AssertBegin:
        case Kind::AssertEnd:
        case Kind::WordBoundary:
        case Kind::NotWordBoundary:
        case Kind::Empty:
            return "";
    }
    return "";  // unreachable: the switch covers every Kind
}

// ---- Which attacks to try ----

void collect_sets(const Node& node, std::vector<ByteSet>& sets) {
    if (node.kind == Kind::Literal || node.kind == Kind::Class) sets.push_back(bytes_in(node));
    if (node.kind == Kind::WordBoundary || node.kind == Kind::NotWordBoundary) {
        sets.push_back(word_bytes());
    }
    for (const Node& child : node.children) collect_sets(child, sets);
}

// Two bytes that belong to exactly the same literals and classes of the pattern behave
// identically, so one representative of each kind is enough. In ".*.*=.*" there are three
// kinds: '=', '\n', and everything else. Trying them all guarantees that a pump of "x" is
// tried, not only "=", with which the pattern would match at once and look harmless.
// The kinds that the fewest sets accept come first: those are the best at breaking a match.
std::vector<uint8_t> representative_bytes(const Node& root) {
    std::vector<ByteSet> sets;
    collect_sets(root, sets);
    std::string order = "xa0A_ !";  // looked at first, for readable attack strings
    for (int i = 0; i < 256; ++i) order += static_cast<char>((i + ' ') % 256);

    std::map<std::vector<bool>, uint8_t> kinds;
    std::multimap<size_t, uint8_t> by_popularity;
    for (const char c : order) {
        const auto byte = static_cast<uint8_t>(c);
        std::vector<bool> membership;
        for (const ByteSet& set : sets) membership.push_back(set[byte]);
        const auto popularity = static_cast<size_t>(std::ranges::count(membership, true));
        if (kinds.try_emplace(std::move(membership), byte).second) {
            by_popularity.emplace(popularity, byte);
        }
    }
    std::vector<uint8_t> out;
    for (const auto& [popularity, byte] : by_popularity) out.push_back(byte);
    return out;
}

// An attack, and the repeat it targets.
struct Candidate {
    Attack attack;
    const Node* repeat;
};

class CandidateFinder {
public:
    explicit CandidateFinder(const Node& root) : favorites_(representative_bytes(root)) {
        // Endings that may make the match fail: the byte that the fewest parts of the pattern
        // accept, a few usual suspects, or nothing at all.
        for (const char c : {static_cast<char>(favorites_[0]), '\n', '!', '\x01'}) {
            const std::string suffix(1, c);
            if (std::ranges::find(suffixes_, suffix) == suffixes_.end()) {
                suffixes_.push_back(suffix);
            }
        }
        suffixes_.push_back("");
        visit(root, "");
    }

    const std::vector<Candidate>& candidates() const { return candidates_; }
    const std::vector<std::string>& suffixes() const { return suffixes_; }

private:
    // `prefix` is a text that leads from the start of the pattern to this node.
    void visit(const Node& node, const std::string& prefix) {
        // Bounded repeats can't be pumped at will: their cost is limited by the pattern, not
        // by the text. The baseline run catches those that are expensive anyway.
        const bool pumpable = node.max == kInfinity || node.max >= kPumps[std::size(kPumps) - 1];
        if (node.kind == Kind::Repeat && pumpable) add_candidates(node, prefix);
        std::string here = prefix;
        for (const Node& child : node.children) {
            visit(child, here);
            if (node.kind == Kind::Concat) here += sample(child, 'a', false);
        }
    }

    void add_candidates(const Node& repeat, const std::string& prefix) {
        std::set<std::string> pumps;
        for (const uint8_t favorite : favorites_) {
            std::string pump = sample(repeat.children[0], favorite, false);
            if (pump.empty()) pump = sample(repeat.children[0], favorite, true);
            if (pump.empty() || !pumps.insert(pump).second) continue;
            for (const std::string& suffix : suffixes_) {
                candidates_.push_back({{prefix, pump, suffix}, &repeat});
            }
        }
    }

    std::vector<uint8_t> favorites_;
    std::vector<std::string> suffixes_;
    std::vector<Candidate> candidates_;
};

// ---- Measuring and classifying ----

debug::Stats count_steps(const Program& program, const std::string& text, bool anchored,
                         uint64_t limit) {
    debug::Stats stats;
    backtrack(program, text, 0, anchored, limit, stats, EmptyLoops::CostLikePcre);
    return stats;
}

struct Growth {
    Verdict verdict;
    double degree;
};

// Decides from steps(4), steps(8), steps(16), ... how the cost grows. For the ratios
// r = steps(2k) / steps(k):
//   polynomial of degree d:  r tends to 2^d, a constant, so log r stays the same;
//   exponential:             steps(2k) is about steps(k)^2, so log r doubles every time.
// Comparing logs separates the two reliably. A fixed limit on r would not: a cubic pattern
// has r = 8, more than some exponential ones have at the start.
Growth classify(const std::vector<uint64_t>& steps, bool aborted) {
    std::vector<double> log_ratios;
    for (size_t i = 0; i + 1 < steps.size(); ++i) {
        const auto before = static_cast<double>(std::max<uint64_t>(steps[i], 1));
        log_ratios.push_back(std::log2(static_cast<double>(steps[i + 1]) / before));
    }
    if (log_ratios.size() < 2) return {aborted ? Verdict::Severe : Verdict::Linear, 0};

    const double degree = log_ratios.back();
    if (degree <= kMaxLinearDegree) return {Verdict::Linear, degree};
    bool exponential = true;
    for (size_t i = 0; i + 1 < log_ratios.size(); ++i) {
        // A flat start followed by growth isn't a clean doubling: treat it as not exponential.
        if (log_ratios[i] <= 0 || log_ratios[i + 1] / log_ratios[i] <= kMinExponentialGrowth) {
            exponential = false;
        }
    }
    return {exponential ? Verdict::Exponential : Verdict::Polynomial, degree};
}

// Runs one attack with growing k until the step limit stops it.
Growth measure(const Program& program, const Attack& attack, uint64_t limit,
               std::vector<LintRow>* rows) {
    std::vector<uint64_t> steps;
    bool aborted = false;
    for (const int k : kPumps) {
        const std::string text = attack.text(k);
        const debug::Stats stats = count_steps(program, text, true, limit);
        aborted = stats.aborted;
        if (!aborted) steps.push_back(stats.steps);
        if (rows) {
            const debug::Stats anywhere = count_steps(program, text, false, limit);
            rows->push_back({k, stats.steps, aborted, anywhere.steps, anywhere.aborted});
        }
        if (aborted) break;
    }
    return classify(steps, aborted);
}

// ---- Explaining ----

std::string quote(std::string_view pattern, const Node& repeat) {
    return "'" + std::string(pattern.substr(repeat.pos, repeat.end - repeat.pos)) + "' at offset " +
           std::to_string(repeat.pos);
}

void collect_repeats(const Node& node, uint8_t byte, std::vector<const Node*>& out) {
    if (node.kind == Kind::Repeat && node.max != 1 && bytes_in(node)[byte]) out.push_back(&node);
    for (const Node& child : node.children) collect_repeats(child, byte, out);
}

// Names two repeats that compete for the pumped byte. This describes a likely cause. It
// doesn't check that the two can really be active on the same stretch of text.
std::string explain(std::string_view pattern, const Node& root, const Candidate& worst) {
    const auto byte = static_cast<uint8_t>(worst.attack.pump[0]);
    const std::string what = "'" + byte_name(byte) + "'";
    std::vector<const Node*> repeats;
    collect_repeats(root, byte, repeats);
    for (const Node* other : repeats) {
        if (other == worst.repeat) continue;
        const bool nested = (other->pos >= worst.repeat->pos && other->end <= worst.repeat->end) ||
                            (worst.repeat->pos >= other->pos && worst.repeat->end <= other->end);
        const Node& first = other->pos < worst.repeat->pos ? *other : *worst.repeat;
        const Node& second = &first == other ? *worst.repeat : *other;
        if (nested) {
            const bool other_outer =
                other->end - other->pos > worst.repeat->end - worst.repeat->pos;
            return "nested repeats: " + quote(pattern, other_outer ? *other : *worst.repeat) +
                   " contains " + quote(pattern, other_outer ? *worst.repeat : *other) +
                   ", so a run of " + what + " can be split between them in many ways";
        }
        return quote(pattern, first) + " and " + quote(pattern, second) +
               " can both consume the same " + what + " characters";
    }
    return quote(pattern, *worst.repeat) + " can consume a run of " + what +
           " characters in more than one way";
}

}  // namespace

std::string Attack::text(int k) const {
    std::string out = prefix;
    for (int i = 0; i < k; ++i) out += pump;
    return out + suffix;
}

LintReport lint(std::string_view pattern, uint64_t step_limit) {
    LintReport report;
    ParseResult parsed;
    Program program;
    try {
        parsed = parse(pattern);
        program = compile(parsed.root, parsed.num_groups);
    } catch (const SyntaxError& error) {
        report.verdict = Verdict::Unsupported;
        report.reason = std::string(error.what()) + " (offset " + std::to_string(error.pos) + ")";
        return report;
    }
    const CandidateFinder finder(parsed.root);

    // Baseline: the shortest text that fits the pattern, with an ending that may break it. This
    // finds patterns that are slow because of their own size, such as (a?){20}a{20}.
    for (const std::string& suffix : finder.suffixes()) {
        const std::string text = sample(parsed.root, 'a', false) + suffix;
        const uint64_t steps = count_steps(program, text, true, step_limit).steps;
        report.baseline_steps = std::max(report.baseline_steps, steps);
    }

    // First look at every attack with a low limit, then measure the worst one properly.
    const Candidate* worst = nullptr;
    std::tuple<Verdict, double> worst_growth;
    for (const Candidate& candidate : finder.candidates()) {
        const Growth growth =
            measure(program, candidate.attack, std::min(kScreeningLimit, step_limit), nullptr);
        const std::tuple<Verdict, double> rank{growth.verdict, growth.degree};
        if (worst && rank <= worst_growth) continue;
        worst = &candidate;
        worst_growth = rank;
        if (growth.verdict == Verdict::Exponential) break;  // it can't get any worse
    }
    if (worst) {
        const Growth growth = measure(program, worst->attack, step_limit, &report.rows);
        report.verdict = growth.verdict;
        report.degree = growth.degree;
        report.attack = worst->attack;
        if (growth.verdict != Verdict::Linear) {
            report.hint = explain(pattern, parsed.root, *worst);
        }
    }
    report.expensive = report.baseline_steps > kExpensive;
    for (const LintRow& row : report.rows) {
        if (row.k == 8 && row.steps > kExpensive) report.expensive = true;
    }
    return report;
}

std::string verdict_name(const LintReport& report) {
    switch (report.verdict) {
        case Verdict::Unsupported:
            return "UNSUPPORTED";
        case Verdict::Linear:
            return "LINEAR";
        case Verdict::Polynomial: {
            const int tenths = static_cast<int>(std::lround(report.degree * 10));
            return "POLYNOMIAL (degree ~" + std::to_string(tenths / 10) + "." +
                   std::to_string(tenths % 10) + ")";
        }
        case Verdict::Severe:
            return "SEVERE (undetermined growth)";
        case Verdict::Exponential:
            return "EXPONENTIAL";
    }
    return "?";  // unreachable: the switch covers every Verdict
}

}  // namespace kleene
