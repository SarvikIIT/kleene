// random_patterns.h: random patterns and texts for the differential tests, plus a shrinker.
//
// A pattern is generated as a small tree, not as a string, because a tree can be shrunk: when
// a pattern fails, replace a node by one of its children or drop a child, and keep the
// change if it still fails. What remains is usually small enough to understand at a glance.
#pragma once

#include <functional>
#include <random>
#include <string>
#include <utility>
#include <vector>

struct PatternTree {
    enum Kind { Leaf, Concat, Alternate, Repeat, Group } kind = Leaf;
    std::string text;  // Leaf: its source, e.g. "[^a]". Repeat: the quantifier.
    std::vector<PatternTree> children;
};

inline std::string to_pattern(const PatternTree& tree) {
    std::string out;
    switch (tree.kind) {
        case PatternTree::Leaf:
            return tree.text;
        case PatternTree::Concat:
            for (const PatternTree& child : tree.children) {
                const bool wrap = child.kind == PatternTree::Alternate;
                out += wrap ? "(?:" + to_pattern(child) + ")" : to_pattern(child);
            }
            return out;
        case PatternTree::Alternate:
            for (const PatternTree& child : tree.children) out += "|" + to_pattern(child);
            return out.substr(1);
        case PatternTree::Repeat: {
            const PatternTree& child = tree.children[0];
            const bool atom = child.kind == PatternTree::Group ||
                              (child.kind == PatternTree::Leaf && !child.text.empty());
            const std::string body = to_pattern(child);
            return (atom ? body : "(?:" + body + ")") + tree.text;
        }
        case PatternTree::Group:
            return "(" + to_pattern(tree.children[0]) + ")";
    }
    return out;
}

// The same pattern with a capture group around every node: a|b* becomes ((a)|((b)*)).
// Extra groups can't change what a pattern matches. `original` receives the numbers of the
// groups that to_pattern() has too, in order.
inline std::string to_fully_grouped_pattern(const PatternTree& tree, int& count,
                                            std::vector<size_t>& original) {
    ++count;
    if (tree.kind == PatternTree::Group) original.push_back(static_cast<size_t>(count));
    if (tree.kind == PatternTree::Leaf) return "(" + tree.text + ")";
    std::string out;
    for (const PatternTree& child : tree.children) {
        if (tree.kind == PatternTree::Alternate && !out.empty()) out += "|";
        out += to_fully_grouped_pattern(child, count, original);
    }
    if (tree.kind == PatternTree::Repeat) out += tree.text;
    return "(" + out + ")";
}

class RandomPatterns {
public:
    explicit RandomPatterns(uint64_t seed) : rng_(seed) {}

    PatternTree pattern() { return tree(4); }

    std::string text() {
        // Mostly the letters that patterns use, plus bytes that test byte handling.
        static const std::string common = "aaabbbccc1 -", rare("\n\x80\xff\x00_", 5);
        std::string out;
        for (size_t n = below(13); n > 0; --n) {
            const std::string& source = below(12) == 0 ? rare : common;
            out += source[below(source.size())];
        }
        return out;
    }

private:
    size_t below(size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng_); }

    PatternTree tree(int depth) {
        const size_t choice = depth == 0 ? 0 : below(10);
        if (choice < 2) return leaf();
        if (choice < 4) return node(PatternTree::Concat, 2 + below(2), depth);
        if (choice < 6) return node(PatternTree::Alternate, 2 + below(2), depth);
        if (choice < 8) return node(PatternTree::Group, 1, depth);
        static const std::vector<std::string> quantifiers = {
            "*", "+", "?", "{2}", "{0,2}", "{1,3}", "{2,}", "{0}", "{1}", "{0,1}"};
        PatternTree repeat = node(PatternTree::Repeat, 1, depth);
        repeat.text = quantifiers[below(below(3) == 0 ? quantifiers.size() : 3)];
        if (below(3) == 0) repeat.text += "?";
        return repeat;
    }

    PatternTree node(PatternTree::Kind kind, size_t num_children, int depth) {
        PatternTree out{kind, "", {}};
        for (size_t i = 0; i < num_children; ++i) out.children.push_back(tree(depth - 1));
        return out;
    }

    PatternTree leaf() {
        static const std::vector<std::string> letters = {"a", "b", "c"};
        static const std::vector<std::string> others = {
            ".",   "[ab]",     "[^a]", "[b-c]", "\\d",    "\\w",      "\\s",    "\\D",
            "\\W", "\\S",      "^",    "$",     "",       "1",        "[^\\d]", "\\xff",
            "-",   "[\\x00a]", "\\b",  "\\B",   "(?i:a)", "(?i:[^b])"};
        const std::vector<std::string>& source = below(2) == 0 ? letters : others;
        return {PatternTree::Leaf, source[below(source.size())], {}};
    }

    std::mt19937_64 rng_;
};

// All trees that are one step simpler than this one.
inline std::vector<PatternTree> simpler(const PatternTree& tree) {
    std::vector<PatternTree> out = tree.children;
    if (tree.kind == PatternTree::Leaf) {
        if (!tree.text.empty()) out.push_back({PatternTree::Leaf, "", {}});
        if (tree.text.size() > 1) out.push_back({PatternTree::Leaf, "a", {}});
    }
    if (tree.kind == PatternTree::Repeat && tree.text.size() > 1) {
        out.push_back({PatternTree::Repeat, "*", tree.children});
    }
    for (size_t i = 0; i < tree.children.size(); ++i) {
        if (tree.children.size() > 1) {
            PatternTree dropped = tree;
            dropped.children.erase(dropped.children.begin() + static_cast<std::ptrdiff_t>(i));
            out.push_back(std::move(dropped));
        }
        for (PatternTree& child : simpler(tree.children[i])) {
            PatternTree changed = tree;
            changed.children[i] = std::move(child);
            out.push_back(std::move(changed));
        }
    }
    return out;
}

// Greedily simplifies a failing (pattern, text) pair for as long as it still fails.
inline void shrink(PatternTree& tree, std::string& text,
                   const std::function<bool(const PatternTree&, const std::string&)>& fails) {
    bool progress = true;
    while (progress) {
        progress = false;
        for (PatternTree& candidate : simpler(tree)) {
            if (to_pattern(candidate).size() >= to_pattern(tree).size()) continue;
            if (!fails(candidate, text)) continue;
            tree = std::move(candidate);
            progress = true;
            break;
        }
        for (size_t i = 0; i < text.size() && !progress; ++i) {
            std::string shorter = text;
            shorter.erase(i, 1);
            if (!fails(tree, shorter)) continue;
            text = std::move(shorter);
            progress = true;
        }
    }
}
