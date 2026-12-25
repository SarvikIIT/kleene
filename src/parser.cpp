// parser.cpp: recursive-descent parser, from pattern string to AST.
//
// Pipeline: pattern -> [Parser] -> AST -> Compiler -> Program -> engines.
// There is one function per grammar rule, and the call stack mirrors the pattern's nesting:
//
//   regex   := alt
//   alt     := concat ('|' concat)*
//   concat  := (repeat | flag)*
//   repeat  := atom quant?          (a second quantifier is an error, as in RE2)
//   quant   := ('*' | '+' | '?' | '{' n (',' m?)? '}') '?'?
//   atom    := literal | escape | '.' | class | '^' | '$' | '\b' | '\B'
//            | '(' alt ')' | '(?:' alt ')' | '(?i:' alt ')' | '(?-i:' alt ')'
//   flag    := '(?i)' | '(?-i)'    (holds until the enclosing group ends)
//
// Reference: the syntax follows RE2 (github.com/google/re2/wiki/Syntax), checked by test.
// The technique is textbook recursive descent; the Cox articles start after this stage.
#include "parser.h"

#include <optional>
#include <utility>

#include "kleene/regex.h"

namespace kleene {
namespace {

constexpr int kMaxRepeat = 1000;   // for one count, and for the product of nested counts
constexpr int kMaxNesting = 1000;  // parentheses; keeps the recursion below the stack limit

// <cctype> depends on the locale, and is undefined for negative chars. These are neither.
bool is_digit(char c) {
    return c >= '0' && c <= '9';
}
bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

int hex_value(char c) {
    if (is_digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void add_range(ByteSet& set, int lo, int hi) {
    for (int b = lo; b <= hi; ++b) set.set(b);
}

// Accept both cases of every letter that has at least one case in the set.
void fold_case(ByteSet& set) {
    for (size_t upper = 'A'; upper <= 'Z'; ++upper) {
        const size_t lower = upper - 'A' + 'a';
        if (set[upper] || set[lower]) set.set(upper).set(lower);
    }
}

struct Quantifier {
    int min, max;
    bool greedy = true;
};

class Parser {
public:
    explicit Parser(std::string_view pattern) : pattern_(pattern) {}

    ParseResult run() {
        Node root = parse_alt();
        // parse_alt stops only at the end or at a ')' that no '(' is waiting for.
        if (!at_end()) fail("unexpected ')'", pos_);
        check_repeat_product(root, kMaxRepeat);
        return {std::move(root), num_groups_};
    }

private:
    [[noreturn]] static void fail(std::string message, size_t pos) {
        throw SyntaxError(std::move(message), pos);
    }

    bool at_end() const { return pos_ == pattern_.size(); }
    bool next_is(char c) const { return !at_end() && pattern_[pos_] == c; }
    bool eat(char c) {
        if (!next_is(c)) return false;
        ++pos_;
        return true;
    }

    // \b or \B, given by its letter.
    bool eat_word_boundary(char letter) {
        if (pos_ + 1 >= pattern_.size() || pattern_[pos_ + 1] != letter) return false;
        pos_ += 2;
        return true;
    }

    // One function per grammar rule.
    Node parse_alt();
    Node parse_concat();
    bool parse_flag();
    Node parse_repeat();
    std::optional<Quantifier> parse_quantifier();
    std::optional<Quantifier> parse_braces();
    std::optional<int> parse_count();
    Node parse_atom();
    Node literal(size_t start, uint8_t byte) const;
    Node parse_group();
    [[noreturn]] void fail_unsupported_group(size_t open) const;

    // Character classes and escapes.
    Node parse_class();
    uint8_t parse_class_byte();
    void reject_posix_class() const;
    std::optional<ByteSet> parse_shorthand();
    uint8_t parse_escaped_byte();

    static void check_repeat_product(const Node& node, int budget);

    std::string_view pattern_;
    size_t pos_ = 0;
    int num_groups_ = 0;
    int depth_ = 0;
    bool ignore_case_ = false;  // (?i) is in force
};

// A node with the given children, or just the child if there is only one.
Node wrap(Kind kind, size_t pos, std::vector<Node> children) {
    if (children.size() == 1) return std::move(children.front());
    Node node{kind, pos};
    node.children = std::move(children);
    return node;
}

Node Parser::parse_alt() {
    const size_t start = pos_;
    std::vector<Node> branches;
    do {
        branches.push_back(parse_concat());
    } while (eat('|'));
    return wrap(Kind::Alternate, start, std::move(branches));
}

Node Parser::parse_concat() {
    const size_t start = pos_;
    std::vector<Node> parts;
    while (!at_end() && !next_is('|') && !next_is(')')) {
        if (!parse_flag()) parts.push_back(parse_repeat());
    }
    if (parts.empty()) return Node{Kind::Empty, start};
    return wrap(Kind::Concat, start, std::move(parts));
}

// (?i) or (?-i). It adds nothing to the tree. It only changes how the letters after it are read.
bool Parser::parse_flag() {
    const std::string_view rest = pattern_.substr(pos_);
    const bool on = rest.starts_with("(?i)"), off = rest.starts_with("(?-i)");
    if (!on && !off) return false;
    ignore_case_ = on;
    pos_ += on ? 4 : 5;
    const size_t after = pos_;
    // RE2 would apply the quantifier to whatever stands before the flag, which is surprising.
    if (parse_quantifier()) fail("a quantifier after a flag is not supported", after);
    return true;
}

Node Parser::parse_repeat() {
    const size_t start = pos_;
    if (parse_quantifier()) fail("nothing to repeat before this quantifier", start);

    Node atom = parse_atom();
    const std::optional<Quantifier> quantifier = parse_quantifier();
    if (!quantifier) return atom;

    const size_t after = pos_;
    if (next_is('+')) {
        fail("possessive or stacked quantifier: not supported, as in RE2; use a group", after);
    }
    if (parse_quantifier()) fail("stacked quantifier: put the inner repeat in a group", after);

    Node repeat{Kind::Repeat, start};
    repeat.end = pos_;
    repeat.min = quantifier->min;
    repeat.max = quantifier->max;
    repeat.greedy = quantifier->greedy;
    repeat.children.push_back(std::move(atom));
    return repeat;
}

// Returns nullopt and consumes nothing if there is no quantifier here.
std::optional<Quantifier> Parser::parse_quantifier() {
    std::optional<Quantifier> result;
    if (eat('*')) {
        result = Quantifier{0, kInfinity};
    } else if (eat('+')) {
        result = Quantifier{1, kInfinity};
    } else if (eat('?')) {
        result = Quantifier{0, 1};
    } else {
        result = parse_braces();
    }
    if (result && eat('?')) result->greedy = false;
    return result;
}

// {n}, {n,} or {n,m}. Anything else, like "{x}", is not a quantifier: the '{' is a literal.
// Well-formed braces with impossible numbers are an error rather than a silent literal.
std::optional<Quantifier> Parser::parse_braces() {
    const size_t start = pos_;
    const auto not_a_quantifier = [&] {
        pos_ = start;
        return std::nullopt;
    };

    if (!eat('{')) return std::nullopt;
    const std::optional<int> min = parse_count();
    if (!min) return not_a_quantifier();
    int max = *min;
    if (eat(',')) {
        max = kInfinity;
        if (!next_is('}')) {
            const std::optional<int> upper = parse_count();
            if (!upper) return not_a_quantifier();
            max = *upper;
        }
    }
    if (!eat('}')) return not_a_quantifier();

    if (*min > kMaxRepeat || max > kMaxRepeat) fail("repeat count is over 1000", start);
    if (max != kInfinity && *min > max) fail("repeat bounds are reversed", start);
    return Quantifier{*min, max};
}

// A decimal number. RE2 doesn't accept leading zeros, which makes "a{01}" literal text.
std::optional<int> Parser::parse_count() {
    if (at_end() || !is_digit(pattern_[pos_])) return std::nullopt;
    if (pattern_[pos_] == '0' && pos_ + 1 < pattern_.size() && is_digit(pattern_[pos_ + 1])) {
        return std::nullopt;
    }
    int value = 0;
    while (!at_end() && is_digit(pattern_[pos_])) {
        value = value * 10 + (pattern_[pos_] - '0');
        if (value > kMaxRepeat) value = kMaxRepeat + 1;  // avoids overflow; still over the limit
        ++pos_;
    }
    return value;
}

Node Parser::parse_atom() {
    const size_t start = pos_;
    switch (pattern_[pos_]) {
        case '(':
            return parse_group();
        case '[':
            return parse_class();
        case '^':
            ++pos_;
            return Node{Kind::AssertBegin, start};
        case '$':
            ++pos_;
            return Node{Kind::AssertEnd, start};
        case '.': {
            ++pos_;
            Node node{Kind::Class, start};
            node.set.set();
            node.set.reset('\n');
            return node;
        }
        case '\\': {
            if (const std::optional<ByteSet> set = parse_shorthand()) {
                Node node{Kind::Class, start};
                node.set = *set;
                return node;
            }
            if (eat_word_boundary('b')) return Node{Kind::WordBoundary, start};
            if (eat_word_boundary('B')) return Node{Kind::NotWordBoundary, start};
            return literal(start, parse_escaped_byte());
        }
        default:
            // Includes a lone ']', '}' and a '{' that doesn't start a quantifier, as in RE2.
            return literal(start, static_cast<uint8_t>(pattern_[pos_++]));
    }
}

// Under (?i) the letter k becomes the class [Kk]. So the engines never hear about flags.
Node Parser::literal(size_t start, uint8_t byte) const {
    Node node{Kind::Literal, start};
    node.byte = byte;
    if (!ignore_case_ || !is_letter(static_cast<char>(byte))) return node;
    Node both{Kind::Class, start};
    both.set.set(byte);
    fold_case(both.set);
    return both;
}

Node Parser::parse_group() {
    const size_t open = pos_++;
    if (++depth_ > kMaxNesting) fail("groups nested deeper than 1000 are not supported", open);

    Node group{Kind::Group, open};
    const bool ignore_case_outside = ignore_case_;
    if (eat('?')) {
        const std::string_view rest = pattern_.substr(pos_);
        if (rest.starts_with("i:") || rest.starts_with("-i:")) {
            ignore_case_ = rest[0] == 'i';
            pos_ += ignore_case_ ? 1 : 2;
        }
        if (!eat(':')) fail_unsupported_group(open);
    } else {
        group.group = ++num_groups_;  // numbered by '(', so before parsing the body
    }
    group.children.push_back(parse_alt());
    if (!eat(')')) fail("missing ')' for this group", open);
    --depth_;
    ignore_case_ = ignore_case_outside;  // a flag ends with the group it stands in
    return group;
}

// Called just after "(?" when no ':' follows. Says which feature it is and why it's missing.
void Parser::fail_unsupported_group(size_t open) const {
    const std::string_view rest = pattern_.substr(pos_);
    if (rest.empty()) fail("missing ')' for this group", open);
    if (rest[0] == '=' || rest[0] == '!') {
        fail("lookahead is not supported: a plain NFA can't express it", open);
    }
    if (rest.starts_with("<=") || rest.starts_with("<!")) {
        fail("lookbehind is not supported: a plain NFA can't express it", open);
    }
    if (rest[0] == '>') {
        fail("atomic groups are not supported: they control backtracking, and there is none", open);
    }
    if (rest[0] == '<' || rest[0] == 'P') {
        fail("named groups are not supported: use a numbered group", open);
    }
    fail("the only flag supported is i, for ignoring case; others are not supported", open);
}

Node Parser::parse_class() {
    const size_t open = pos_++;
    const bool negated = eat('^');
    Node node{Kind::Class, open};

    // A ']' in first position is a literal, so "[]" alone is unclosed rather than empty.
    for (bool first = true; first || !next_is(']'); first = false) {
        if (at_end()) fail("missing ']' for this class", open);
        reject_posix_class();
        if (const std::optional<ByteSet> set = parse_shorthand()) {
            node.set |= *set;
            continue;
        }
        const size_t range_start = pos_;
        const uint8_t lo = parse_class_byte();
        uint8_t hi = lo;
        // A '-' makes a range unless it is the last character of the class.
        if (next_is('-') && pos_ + 1 < pattern_.size() && pattern_[pos_ + 1] != ']') {
            ++pos_;
            const size_t hi_start = pos_;
            if (parse_shorthand()) fail("a shorthand like \\d can't end a range", hi_start);
            hi = parse_class_byte();
        }
        if (lo > hi) fail("class range is reversed", range_start);
        add_range(node.set, lo, hi);
    }
    ++pos_;                                 // the closing ']'
    if (ignore_case_) fold_case(node.set);  // before negating: (?i)[^k] excludes K too
    if (negated) node.set.flip();
    return node;
}

uint8_t Parser::parse_class_byte() {
    if (next_is('\\')) return parse_escaped_byte();
    return static_cast<uint8_t>(pattern_[pos_++]);
}

// [[:alpha:]] would otherwise parse without complaint as the class "[:alph" plus a ']'.
void Parser::reject_posix_class() const {
    const std::string_view rest = pattern_.substr(pos_);
    if (rest.starts_with("[:") && rest.find(":]", 2) != std::string_view::npos) {
        fail("POSIX classes like [:alpha:] are not supported", pos_);
    }
}

// \d \w \s and their negations. Returns nullopt and consumes nothing if it's something else.
std::optional<ByteSet> Parser::parse_shorthand() {
    if (!next_is('\\') || pos_ + 1 == pattern_.size()) return std::nullopt;
    const char letter = pattern_[pos_ + 1];
    ByteSet set;
    switch (letter) {
        case 'd':
        case 'D':
            add_range(set, '0', '9');
            break;
        case 'w':
        case 'W':
            set = word_bytes();
            break;
        case 's':
        case 'S':
            for (const char c : {'\t', '\n', '\f', '\r', ' '}) set.set(c);  // no \v, as in RE2
            break;
        default:
            return std::nullopt;
    }
    pos_ += 2;
    const bool negated = letter < 'a';  // the uppercase letters negate
    return negated ? ~set : set;
}

// An escape that stands for exactly one byte.
uint8_t Parser::parse_escaped_byte() {
    const size_t start = pos_++;
    if (at_end()) fail("trailing backslash", start);
    const char c = pattern_[pos_++];
    switch (c) {
        case 'n':
            return '\n';
        case 't':
            return '\t';
        case 'r':
            return '\r';
        case 'f':
            return '\f';
        case 'v':
            return '\v';
        case 'x': {
            const std::string_view digits = pattern_.substr(pos_, 2);
            if (digits.starts_with('{')) fail("\\x{...} is not supported: use \\xHH", start);
            if (digits.size() < 2 || hex_value(digits[0]) < 0 || hex_value(digits[1]) < 0) {
                fail("\\x needs exactly two hex digits", start);
            }
            pos_ += 2;
            return static_cast<uint8_t>(hex_value(digits[0]) * 16 + hex_value(digits[1]));
        }
        case '0':
            fail("\\0 and octal escapes are not supported: use \\x00", start);
        case 'b':
        case 'B':
            fail("\\b and \\B are not supported inside a class", start);
        default:
            break;
    }
    if (is_digit(c)) {
        fail("backreferences are not supported: they can't be matched in linear time", start);
    }
    if (is_letter(c)) fail(std::string("escape \\") + c + " is not supported", start);
    if (static_cast<uint8_t>(c) >= 0x80) fail("only ASCII punctuation can be escaped", start);
    return static_cast<uint8_t>(c);  // escaped punctuation stands for itself
}

// Counted repeats are compiled by copying, so nested counts multiply: ((a{100}){100}){100}
// would be a million copies. Like RE2, reject the pattern if any product is over the limit.
// `budget` is how many copies are still allowed here; dividing instead of multiplying can't
// overflow. For {n,} the copies are n, so * and + never use up any budget.
void Parser::check_repeat_product(const Node& node, int budget) {
    if (node.kind == Kind::Repeat) {
        const int copies = node.max == kInfinity ? node.min : node.max;
        if (copies > 0) budget /= copies;
        if (budget == 0) fail("nested repeat counts multiply to over 1000", node.pos);
    }
    for (const Node& child : node.children) check_repeat_product(child, budget);
}

// ---- Debug printers ----

std::string repeat_name(const Node& node) {
    std::string out;
    if (node.min == 0 && node.max == kInfinity) {
        out = "*";
    } else if (node.min == 1 && node.max == kInfinity) {
        out = "+";
    } else if (node.min == 0 && node.max == 1) {
        out = "?";
    } else {
        out = "{" + std::to_string(node.min);
        if (node.max != node.min) out += ",";
        if (node.max != node.min && node.max != kInfinity) out += std::to_string(node.max);
        out += "}";
    }
    return node.greedy ? out : out + "?";
}

std::string node_name(const Node& node) {
    switch (node.kind) {
        case Kind::Literal:
            return "'" + byte_name(node.byte) + "'";
        case Kind::Class:
            return class_name(node.set);
        case Kind::Concat:
            return "cat";
        case Kind::Alternate:
            return "alt";
        case Kind::Repeat:
            return repeat_name(node);
        case Kind::Group:
            return node.group == kNonCapturing ? "group" : "group" + std::to_string(node.group);
        case Kind::AssertBegin:
            return "^";
        case Kind::AssertEnd:
            return "$";
        case Kind::WordBoundary:
            return "\\b";
        case Kind::NotWordBoundary:
            return "\\B";
        case Kind::Empty:
            return "empty";
    }
    return "?";  // unreachable: the switch covers every Kind
}

void append_tree(const Node& node, size_t depth, std::string& out) {
    out += std::string(2 * depth, ' ') + node_name(node) + "\n";
    for (const Node& child : node.children) append_tree(child, depth + 1, out);
}

}  // namespace

std::string byte_name(int b) {
    if (b == '\n') return "\\n";
    // Escaped so that no name is ambiguous: [\^a] is a set of two bytes, [^a] is a negation.
    if (b == '\\' || b == '\'' || b == '-' || b == '[' || b == ']' || b == '^') {
        return std::string("\\") + static_cast<char>(b);
    }
    if (b >= 0x20 && b < 0x7f) return std::string(1, static_cast<char>(b));
    const char* digits = "0123456789abcdef";
    return std::string("\\x") + digits[b / 16] + digits[b % 16];
}

std::string class_name(ByteSet set) {
    std::string out = "[";
    if (set.count() > 128) {  // mostly full, so its complement is shorter: '.' is [^\n]
        out += '^';
        set.flip();
    }
    for (int lo = 0; lo < 256; ++lo) {
        if (!set[lo]) continue;
        int hi = lo;
        while (hi + 1 < 256 && set[hi + 1]) ++hi;
        out += byte_name(lo);
        if (hi > lo + 1) out += '-';
        if (hi > lo) out += byte_name(hi);
        lo = hi;
    }
    return out + "]";
}

ParseResult parse(std::string_view pattern) {
    return Parser(pattern).run();
}

std::string to_string(const Node& node) {
    std::string out = node_name(node);
    if (node.children.empty()) return out;
    char separator = '(';
    for (const Node& child : node.children) {
        out += separator + to_string(child);
        separator = ' ';
    }
    return out + ")";
}

std::string to_tree(const Node& node) {
    std::string out;
    append_tree(node, 0, out);
    return out;
}

}  // namespace kleene
