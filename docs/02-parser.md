# 02: The parser

Code: `src/parser.cpp`, `src/ast.h`. Tests: `tests/parser_test.cpp`. Try it: `./build/debug/kdump 'a(b|c)*d'`.

## Its job
The parser turns the pattern string into a tree (the AST) that says what the pattern *means*, or throws a `SyntaxError` with a reason and a byte position. After this stage nobody looks at the pattern text again. Precedence, escapes and brackets are all settled here, so the compiler can be a simple walk over the tree.

## Data structures
One struct, `Node`, with a `kind` tag. Each kind uses a few of the fields:

| Kind | Fields used | Example |
|---|---|---|
| `Literal` | `byte` | `a`, `\x41` |
| `Class` | `set` (256 bits, one per byte value) | `[a-z]`, `\d`, `.` |
| `Concat`, `Alternate` | `children` (two or more) | `ab`, `a\|b` |
| `Repeat` | `children[0]`, `min`, `max`, `greedy` | `a*`, `a{2,5}?` |
| `Group` | `children[0]`, `group` (number, or -1) | `(a)`, `(?:a)` |
| `AssertBegin`, `AssertEnd`, `Empty` | none | `^`, `$`, `()` |
| `WordBoundary`, `NotWordBoundary` | none | `\b`, `\B` |

Two simplifications happen here so that later stages have fewer cases:
- `.`, `\d` and `[a-z]` all become `Class`. To the engines they are the same thing: a set of allowed bytes.
- `*`, `+` and `?` are just `Repeat` with bounds (0, ∞), (1, ∞) and (0, 1).

Every node also stores `pos`, where it starts in the pattern. Errors and the linter's hints use it.

## The algorithm: recursive descent
There is one function per grammar rule, and each calls the rule that binds more tightly:

```
parse_alt      a|b        loosest
  parse_concat   ab
    parse_repeat   a*
      parse_atom     a  [a-z]  \d  ^  (...)      tightest
        parse_group    calls parse_alt again: this is the recursion
```

This is how **precedence** works, without any precedence table. In `ab|cd*`, `parse_alt` splits at `|` first, so the `|` ends up nearest the root. `parse_repeat` sees only one atom, so the `*` applies to `d`, not to `cd`.

A position `pos_` moves left to right through the pattern. Only one place backs up: `parse_braces`. It tries to read `{n,m}`, and if the text doesn't fit, it returns to the `{`, which is then a literal.

## Worked trace: `a(b|c)*d`

| `pos_` | Next | What happens |
|---|---|---|
| 0 | `a` | `parse_alt` → `parse_concat` → `parse_repeat` → `parse_atom` returns `'a'`. The next char is `(`, so there is no quantifier. |
| 1 | `(` | `parse_group` assigns number 1 *before* parsing the body, then calls `parse_alt`. |
| 2 | `b` | The inner `parse_concat` collects `'b'` and stops at `\|`. |
| 3 | `\|` | The inner `parse_alt` consumes it and starts a second branch. |
| 4 | `c` | The second branch collects `'c'` and stops at `)`. `parse_alt` returns `alt('b' 'c')`. |
| 5 | `)` | `parse_group` consumes it and returns `group1(alt('b' 'c'))`. |
| 6 | `*` | Back in the outer `parse_repeat`: the quantifier wraps the whole group. |
| 7 | `d` | Collected as the third part of the outer concat. |
| 8 | end | `parse_concat` returns `cat('a' *(group1(alt('b' 'c'))) 'd')`. |

## Complexity
- **Time:** O(n) for a pattern of n bytes in practice. Each byte is consumed once. `parse_braces` can re-read digits after a failed attempt, but those digits then become ordinary literals and are never retried. One exception: `reject_posix_class` scans ahead for `:]` at each `[:` inside a class, which is O(n²) for a hostile pattern like `[[:[:[:…`.
- **Space:** O(n) nodes, plus call stack proportional to the nesting depth, which is capped.

## Limits that protect the rest of the engine
- **Nesting depth ≤ 1000.** Each `(` costs a few stack frames. Without a cap, a pattern of a million `(` would crash the process, which is a poor look for an engine whose selling point is safety on hostile input. Measured on this machine: 1000 nested groups parse within a 1 MB stack in Release and 4 MB in Debug with sanitizers. The Linux default is 8 MB.
- **Repeat count ≤ 1000, also for the product of nested counts.** The compiler copies the body of a counted repeat, so `((a{100}){100}){100}` would mean a million copies. `(?:(?:(?:){1000}){1000}){1000}` is worse: a billion iterations that emit nothing, so a limit on program *size* would never notice.

## Ignoring case: `(?i)`
The flag never reaches the tree. While it is in force, the parser reads the letter `k` as the class `[Kk]`, and adds the other case to every letter in a class. So the compiler and the engines need no change at all.

It holds until the enclosing group ends: in `(a(?i)b)c` only the `b` ignores case. `parse_group` saves the setting and restores it at the `)`. `(?i:...)` is the same thing with its own group, and `(?-i)` switches the flag off.

In a negated class the folding comes first: `(?i)[^k]` is "neither k nor K". Only ASCII letters are folded, as in RE2 when it works on bytes.

## Edge cases (all checked against RE2)
| Pattern | Meaning |
|---|---|
| `a{x}`, `a{,5}`, `a{01}` | Not a quantifier, so `{` is a literal. A leading zero counts as "doesn't fit". |
| `a{1001}`, `a{5,2}` | Well-formed quantifier with impossible numbers: an error. |
| `a**`, `a{2}{3}` | Error. `a*?` is fine: that `?` means lazy. |
| `[]a]`, `[^]a]` | A `]` in first position is a literal. So `[]` alone is *unclosed*, not empty. |
| `[a-]`, `[\d-a]` | The `-` is a literal: nothing after it, or no single byte before it. |
| `[^\d\D]` | Valid, but it matches nothing. |
| `[^a]` | Matches `\n` too. Only `.` excludes `\n`. |
| `\s` | Does **not** include `\v`. PCRE2's does. |
| `[[:alpha:]]` | Rejected. Read naively, it is the class `[:alph` followed by a literal `]`: wrong and silent. |

## Questions and answers
**Why recursive descent and not a parser generator?** The grammar has six rules. Hand-written code is shorter than the generator's setup, and it gives precise error messages.

**How does precedence work without a table?** Each rule calls the next tighter one. The loosest operator is split first and ends up nearest the root.

**Why does each node need `kind` plus unused fields? Isn't that wasteful?** Yes, by some bytes per node, but patterns are tiny and the AST is thrown away after compiling. In return, every tree walk is a plain `switch`.

**Why number groups before parsing the body?** Groups are numbered by their opening parenthesis. In `((a)b)` the outer group must be 1, and the inner one is parsed first to completion.

**How do you know your syntax matches RE2's?** A test generates random strings from regex fragments and checks that both libraries agree on which are valid. Deliberate omissions are excluded by their error message, and a separate test lists them.

**What if someone passes a hostile pattern?** Depth, counts and count products are capped, and the tests run under AddressSanitizer with a million open parentheses.
