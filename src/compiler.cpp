// compiler.cpp: Thompson's construction, from AST to Program.
//
// Pipeline: pattern -> Parser -> AST -> [Compiler] -> Program -> engines.
//
// Each AST node becomes a fragment of code that is entered at its first instruction and left
// by falling off its end. Fragments are glued together by placing them next to each other, so
// the only jumps needed are those for choices (Split) and for skipping over code (Jmp).
// The order of a Split's two targets encodes priority: greedy or lazy, left or right branch.
//
// Reference: Cox, regexp2 ("Compiling Regular Expressions to VM code"), plus one rule that
// RE2 added later: a star over something that can match empty (see compile_star).
#include "compiler.h"

#include <algorithm>

#include "kleene/regex.h"
#include "parser.h"

namespace kleene {
namespace {

class Compiler {
public:
    explicit Compiler(size_t max_size) : max_size_(max_size) {}

    Program run(const Node& root, int num_groups) {
        emit(Op::Save).slot = 0;  // group 0 is the whole match
        compile(root);
        emit(Op::Save).slot = 1;
        emit(Op::Match);
        program_.num_slots = 2 * (static_cast<size_t>(num_groups) + 1);
        return std::move(program_);
    }

private:
    uint32_t here() const { return static_cast<uint32_t>(program_.insts.size()); }

    // Checking here, not after compiling, means a huge pattern can't use up memory first.
    Inst& emit(Op op) {
        if (program_.insts.size() >= max_size_) throw SyntaxError("pattern too large", 0);
        return program_.insts.emplace_back(Inst{op});
    }

    // Emits a Split whose targets aren't known yet; patch_split fills them in.
    uint32_t emit_split() {
        const uint32_t pc = here();
        emit(Op::Split);
        return pc;
    }

    // Greedy tries the body before the exit, lazy the exit before the body.
    void patch_split(uint32_t pc, uint32_t body, uint32_t exit, bool greedy) {
        program_.insts[pc].x = greedy ? body : exit;
        program_.insts[pc].y = greedy ? exit : body;
    }

    void compile(const Node& node);
    void compile_alternate(const Node& node);
    void compile_repeat(const Node& node);
    void compile_star(const Node& body, bool greedy);
    void compile_plus(const Node& body, bool greedy);

    Program program_;
    size_t max_size_;
};

void Compiler::compile(const Node& node) {
    switch (node.kind) {
        case Kind::Literal:
            emit(Op::Byte).byte = node.byte;
            break;
        case Kind::Class:
            emit(Op::Class).cls = static_cast<uint32_t>(program_.classes.size());
            program_.classes.push_back(node.set);
            break;
        case Kind::Concat:
            for (const Node& child : node.children) compile(child);
            break;
        case Kind::Alternate:
            compile_alternate(node);
            break;
        case Kind::Repeat:
            compile_repeat(node);
            break;
        case Kind::Group:
            if (node.group == kNonCapturing) {
                compile(node.children[0]);
            } else {
                const uint32_t slot = 2 * static_cast<uint32_t>(node.group);
                emit(Op::Save).slot = slot;
                compile(node.children[0]);
                emit(Op::Save).slot = slot + 1;
            }
            break;
        case Kind::AssertBegin:
            emit(Op::AssertBegin);
            break;
        case Kind::AssertEnd:
            emit(Op::AssertEnd);
            break;
        case Kind::WordBoundary:
            emit(Op::WordBoundary);
            break;
        case Kind::NotWordBoundary:
            emit(Op::NotWordBoundary);
            break;
        case Kind::Empty:
            break;  // matching nothing takes no code
    }
}

// a|b|c:      split L1, L2
//         L1: a
//             jmp end
//         L2: split L3, L4      (the rest is an alternation again)
//         ...
void Compiler::compile_alternate(const Node& node) {
    std::vector<uint32_t> jumps_to_end;
    for (size_t i = 0; i + 1 < node.children.size(); ++i) {
        const uint32_t split = emit_split();
        compile(node.children[i]);
        jumps_to_end.push_back(here());
        emit(Op::Jmp);
        patch_split(split, split + 1, here(), /*greedy=*/true);  // the left branch goes first
    }
    compile(node.children.back());
    for (const uint32_t jmp : jumps_to_end) program_.insts[jmp].x = here();
}

void Compiler::compile_repeat(const Node& node) {
    const Node& body = node.children[0];
    if (node.max == kInfinity) {
        if (node.min == 0) return compile_star(body, node.greedy);
        // e{3,} is e e e+, not e e e e*. The two differ if e can match empty: e* could start
        // one more, empty, iteration after the required ones, and overwrite their captures.
        for (int i = 1; i < node.min; ++i) compile(body);
        return compile_plus(body, node.greedy);
    }
    for (int i = 0; i < node.min; ++i) compile(body);

    // The optional copies are nested, (e(e(e)?)?)?, not side by side, e?e?e?. Side by side,
    // "a" could be matched by any of the three copies: more paths, same result. Nested, a
    // copy is only reachable through the previous one, so every split exits to the same end.
    std::vector<uint32_t> splits;
    for (int i = node.min; i < node.max; ++i) {
        splits.push_back(emit_split());
        compile(body);
    }
    for (const uint32_t split : splits) patch_split(split, split + 1, here(), node.greedy);
}

// e*:  L1: split L2, L3
//      L2: e
//          jmp L1
//      L3:
//
// If e can match empty, that loop is subtly wrong. After an empty iteration, control returns
// to L1 at the same position. Engines that refuse to visit a pc twice at one position then
// drop the thread, though it should leave the loop. So compile it as (e+)? instead: there, the
// split after the body is a different instruction from the one before it, and can exit.
// Example: (?:c??)* on "c" must match "" (the lazy c?? prefers empty), not "c".
void Compiler::compile_star(const Node& body, bool greedy) {
    const uint32_t split = emit_split();
    if (nullable(body)) {
        compile_plus(body, greedy);
    } else {
        compile(body);
        emit(Op::Jmp).x = split;
    }
    patch_split(split, split + 1, here(), greedy);
}

// e+:  L1: e
//          split L1, L3
//      L3:
void Compiler::compile_plus(const Node& body, bool greedy) {
    const uint32_t start = here();
    compile(body);
    const uint32_t split = emit_split();
    patch_split(split, start, here(), greedy);
}

// True if every match must begin at position 0. It has to look at the whole tree: checking
// only whether the pattern starts with '^' would wrongly call "^a|b" anchored.
// "False" is always safe, it only costs speed, so rare forms like "(?:)^a" are not detected.
bool anchored_begin(const Node& node) {
    switch (node.kind) {
        case Kind::AssertBegin:
            return true;
        case Kind::Concat:
        case Kind::Group:
            return anchored_begin(node.children[0]);
        case Kind::Alternate:
            return std::ranges::all_of(node.children, anchored_begin);
        case Kind::Repeat:
            return node.min >= 1 && anchored_begin(node.children[0]);
        default:
            return false;
    }
}

// The bytes that every match must start with: "GET /" for "GET /\\w+". Follow the program from
// its start for as long as there is only one way to go and it consumes a fixed byte.
std::string literal_prefix(const Program& program) {
    std::string prefix;
    for (uint32_t pc = program.start;; ++pc) {
        const Inst& inst = program.insts[pc];
        if (inst.op == Op::Byte) {
            prefix += static_cast<char>(inst.byte);
        } else if (inst.op != Op::Save) {
            return prefix;
        }
    }
}

// Cuts 0..255 into ranges, so that every instruction accepts either all bytes of a range or none.
// A range has to begin wherever an instruction accepts a byte but not the one before it, or the
// other way round.
void find_byte_classes(Program& program) {
    ByteSet begins;
    for (const Inst& inst : program.insts) {
        if (inst.op == Op::WordBoundary || inst.op == Op::NotWordBoundary)
            program.has_word_boundary = true;
        if (inst.op != Op::Byte) continue;
        begins.set(inst.byte);
        if (inst.byte < 255) begins.set(inst.byte + 1u);
    }
    for (const ByteSet& set : program.classes) begins |= set ^ (set << 1);
    if (program.has_word_boundary) begins |= word_bytes() ^ (word_bytes() << 1);

    for (size_t byte = 1; byte < 256; ++byte) {
        if (begins[byte]) ++program.num_byte_classes;
        program.byte_class[byte] = static_cast<uint8_t>(program.num_byte_classes - 1);
    }
}

}  // namespace

bool nullable(const Node& node) {
    switch (node.kind) {
        case Kind::Literal:
        case Kind::Class:
            return false;
        case Kind::Concat:
            return std::ranges::all_of(node.children, nullable);
        case Kind::Alternate:
            return std::ranges::any_of(node.children, nullable);
        case Kind::Repeat:
            return node.min == 0 || nullable(node.children[0]);
        case Kind::Group:
            return nullable(node.children[0]);
        case Kind::AssertBegin:
        case Kind::AssertEnd:
        case Kind::WordBoundary:
        case Kind::NotWordBoundary:
        case Kind::Empty:
            return true;
    }
    return true;  // unreachable: the switch covers every Kind
}

Program compile(const Node& root, int num_groups, size_t max_size) {
    Program program = Compiler(max_size).run(root, num_groups);
    program.anchored_begin = anchored_begin(root);
    program.prefix = literal_prefix(program);
    find_byte_classes(program);
    return program;
}

std::string Program::dump() const {
    std::string out;
    for (size_t pc = 0; pc < insts.size(); ++pc) {
        const Inst& inst = insts[pc];
        out += std::to_string(pc) + ": ";
        switch (inst.op) {
            case Op::Byte:
                out += "byte '" + byte_name(inst.byte) + "'";
                break;
            case Op::Class:
                out += "class " + class_name(classes[inst.cls]);
                break;
            case Op::Split:
                out += "split " + std::to_string(inst.x) + ", " + std::to_string(inst.y);
                break;
            case Op::Jmp:
                out += "jmp " + std::to_string(inst.x);
                break;
            case Op::Save:
                out += "save " + std::to_string(inst.slot);
                break;
            case Op::AssertBegin:
                out += "assert_begin";
                break;
            case Op::AssertEnd:
                out += "assert_end";
                break;
            case Op::WordBoundary:
                out += "word_boundary";
                break;
            case Op::NotWordBoundary:
                out += "not_word_boundary";
                break;
            case Op::Match:
                out += "match";
                break;
        }
        out += "\n";
    }
    return out;
}

}  // namespace kleene
