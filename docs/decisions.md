# Decisions

Every non-obvious choice, as Decision / Alternatives / Why / Cost.

## Build and project

### GoogleTest and Google Benchmark are fetched and pinned; RE2 and PCRE2 are system packages
- **Alternatives:** system packages for all four, or fetching all four.
- **Why:** the test framework must work on any machine, so it is pinned by release tag. RE2 and PCRE2 are only things we compare against, and building RE2 also means building Abseil.
- **Cost:** benchmark numbers depend on the distribution's RE2 and PCRE2 versions, so those versions are recorded with the results. Without them, the comparison targets are skipped.

## Parser and AST

### The AST is one struct with a `Kind` enum
- **Alternatives:** `std::variant` of node types, or a class hierarchy with virtual functions.
- **Why:** every tree walk is a plain recursive `switch`. A variant needs a visitor for each walk, plus indirection because the type is recursive.
- **Cost:** each node carries fields that its kind doesn't use, and the compiler can't stop you from reading the wrong one.

### `.`, `\d` and `[...]` all become one `Class` node
- **Alternatives:** a separate node (and later an instruction) for each.
- **Why:** to an engine, all three ask "is this byte in the set?". One case means less code and fewer bugs.
- **Cost:** 32 bytes per class, even for simple ones.

### Patterns and texts are bytes, not UTF-8
- **Alternatives:** decode UTF-8 in the compiler, as RE2 does by default.
- **Why:** it keeps every engine a machine over 256 symbols. The upgrade changes only the compiler.
- **Cost:** `.` matches one byte of a multi-byte character, not the whole character.

### `.` doesn't match `\n`
- **Why:** it is the default in both RE2 and PCRE, so results stay comparable. `[^a]` does match `\n`, also as in RE2.

### Repeat counts are capped at 1000, including the product of nested counts
- **Alternatives:** limit only the size of the compiled program.
- **Why:** counted repeats are compiled by copying. A size limit misses `(?:(?:(?:){1000}){1000}){1000}`, which loops a billion times and emits nothing. RE2 uses the same two rules.
- **Cost:** some valid patterns are rejected, such as `(\d{100}){20}`.

### Stacked quantifiers (`a**`) are an error
- **Why:** RE2 and Perl reject them, and `a*+` means "possessive" in PCRE. An error is safer than a different meaning.

### Backreferences and lookaround are rejected
- **Alternatives:** a backtracking fallback for these patterns.
- **Why:** matching with backreferences is NP-hard in general, so a fallback would break the linear-time guarantee. A plain NFA has no way to express lookaround.
- **Cost:** some PCRE patterns can't be used.

### `(?i)` is resolved in the parser (S3)
- **Alternatives:** a case-folding variant of the `byte` instruction, or lowering the text.
- **Why:** a letter simply becomes a class of two bytes, and nothing after the parser needs to know.
- **Cost:** `(?i)mozilla` has no literal prefix, so it can't use the fast search. Only ASCII letters are folded.

### Differences from RE2's syntax
RE2 accepts all of these and kleene rejects them with a clear message. `ParserVsRe2.IntentionalDifferences` pins the list.

| Pattern | Why kleene rejects it |
|---|---|
| `(?s)`, `(?m)`, `(?U)`, and combinations such as `(?im)` | Only `i` is supported |
| `a(?i)*` | RE2 applies the `*` to the `a`, across the flag. That is surprising, so it is an error |
| `(?P<n>a)`, `(?<n>a)`, `[[:alpha:]]`, `\pN`, `\A`, `\z`, `\Q..\E`, `\C`, `\a`, `\x{41}` | Out of scope |
| `\0`, `\07` | Too close to backreferences; `\x00` is unambiguous |
| More than 1000 nested groups | Protects the recursive parser's call stack |
| `a{99999999999}` | RE2 silently treats a number this large as literal text. An error is more helpful, and consistent with `a{1001}` |

## Compiler

### Compile to a flat instruction list, shared by all engines
- **Alternatives:** a graph of heap-allocated NFA nodes, or a separate form for each engine.
- **Why:** a state is just an index, so visited sets and DFA states are sets of integers. Sharing one program makes the comparison between backtracking and lockstep execution fair: only the strategy differs.
- **Cost:** counted repeats are copied, so `a{1000}` is 1000 instructions.

### A star over a nullable body compiles to `(e+)?`
- **Alternatives:** the textbook loop, plus special handling of empty iterations in each engine.
- **Why:** the textbook loop gives wrong matches when combined with "each pc once per position". Fixing it in the compiler fixes all engines at once. RE2 does the same.
- **Cost:** one extra rule, and a helper to compute whether a node is nullable.

### The program size limit is 100,000 instructions
- **Why:** the guarantee is O(|program| × |text|), which means little if |program| is unbounded. It is checked on every emit.
- **Cost:** very large generated patterns are rejected.

## Backtracker

### A deliberately naive backtracker
- **Alternatives:** none at all, or one that remembers visited (pc, position) pairs, as RE2's BitState does.
- **Why:** it shows the problem that the rest of the project solves, it is the linter's measuring instrument, and it is a second opinion in tests. Remembering visited pairs would make it polynomial and defeat the first two purposes.
- **Cost:** `Engine::Auto` must never choose it.

### Empty loops are cut off per path
- **Alternatives:** rely on the step limit, or on a global visited set.
- **Why:** without a check, `(a*)*` loops forever. Remembering only where *the current path* last passed each split is enough to stop it, and leaves the exponential blow-up intact.
- **Cost:** one extra array entry per instruction.

### Explicit stacks instead of recursion
- **Alternatives:** recursive functions, which are shorter.
- **Why:** the recursion depth would grow with the text, and a long text would overflow the C++ stack. This is a known way to crash `std::regex`.
- **Cost:** undoing captures needs explicit "restore" entries on the stack.

### Difference from Perl and PCRE: captures of an empty last iteration
- `(a|)*` on `aa`: Perl reports group 1 as `2-2` (it runs one more, empty, iteration). RE2 and kleene report `1-2`. The overall match is the same. kleene follows RE2.

## Pike VM and API

### Leftmost-first matching, not POSIX leftmost-longest
- **Why:** it is what Perl, PCRE, RE2 and most users expect, and it makes results directly comparable with RE2.
- **Cost:** `a|ab` on `ab` matches only `a`, which surprises people who expect the longest match.

### `visited` is a sparse set
- **Alternatives:** a bitmap cleared for every byte, or an array of "last visited at position" stamps.
- **Why:** O(1) clear, with memory proportional to the program. Stamps would work as well, but the sparse set is the standard structure for this and is also useful in the DFA.
- **Cost:** two arrays, and an indirection per lookup.

### `full_match` runs a second, wrapped program
- **Alternatives:** search and check the bounds (wrong: `a|ab` on `ab`), or a flag in every engine.
- **Why:** `^(?:pattern)$` says exactly what is meant, and the engines need no extra mode.
- **Cost:** every pattern is compiled twice.

### `find_all` skips an empty match directly after another match
- **Why:** RE2's `GlobalReplace` does this. `a*` on `a` gives `[0,1)`, not also `[1,1)`.

### `find_all` and `count_all` used to be quadratic
- `a.*b|a` on `aaaa…`: every search reads to the end looking for a `b`, then settles for one `a`. With n matches of O(n) each, that is O(n²). The first version documented this as a limit, as Rust's `regex` does. Now there is a second method for such cases: see "Finding all matches".

### Backtracking to the step limit throws
- **Alternatives:** return "no match".
- **Why:** giving up isn't the same as knowing there is no match.

## Testing

### RE2 is the reference, checked on random patterns
- **Alternatives:** hand-written tests only, or comparing kleene's own engines with each other.
- **Why:** the engines share the parser and compiler, so a compiler bug fools them all. RE2 is independent. The random test found a compiler bug that every hand-written test had missed (see the bug log).
- **Cost:** it needs RE2 installed, and it only covers syntax that both support.

### The one kind of disagreement that is excused: RE2 contradicting itself
- **What happens:** for some patterns that loop over an empty match, RE2's answer changes when a capture group is added, which should never affect *what* matches. On the text `1`, `(?:b{0}|1+?)*` matches `[0,0)` but `((?:b{0}|1+?)*)` matches `[0,1)`. kleene and Perl give `[0,0)` for both. (Checked with Ubuntu's RE2 package 20250805.)
- **Rule:** a disagreement is excused only if RE2 gives *exactly* kleene's answers, captures included, once every node of the pattern is wrapped in its own group. Anything else fails the test.
- **Why not a list of known patterns?** A list could hide a new bug in kleene. This rule can't: RE2 itself has to confirm kleene's answer.
- **How often:** 68 of 960,000 random pairs.

### `e{n,}` is n-1 copies followed by `e+`
- **Alternatives:** n copies followed by `e*`, the direct translation.
- **Why:** they differ when `e` can match empty, and RE2 uses the first form.

### The fuzz target compares engines with each other (S4)
- **Alternatives:** call RE2 from the fuzz target as well.
- **Why:** it needs no library but clang's own, and it reaches odd syntax that the random pattern generator never writes.
- **Cost:** it can't see bugs in the parser or compiler, because all engines run the same program. This was tested by putting two old bugs back. A wrong `fresh` flag in the DFA was found after 2,427 runs. A wrong rule for nullable stars wasn't found in 635,069; the comparison with RE2 finds that one at once. The two tests complement each other.

## Lazy DFA and engine choice

### Build DFA states lazily
- **Alternatives:** full subset construction ahead of time, or no DFA at all.
- **Why:** the full DFA can have 2^|program| states. Lazily, there is at most one new state per byte read.
- **Cost:** the DFA changes during a search, so threads can't simply share it.

### The cache budget is 8 MB per DFA, counted in bytes
- **Alternatives:** a maximum number of states.
- **Why:** a state costs 1 KB plus 4 bytes per pc in its key. With 100,000-instruction programs, 10,000 states could take 4 GB.
- **Cost:** a long-lived program with thousands of patterns could hold 8 MB for each, times the number of threads that use it.

### When the cache is full, clear all of it
- **Alternatives:** evict the least recently used states.
- **Why:** other states' tables hold the numbers of evicted states, and finding those references is expensive. Clearing is simple, and the useful states come back quickly.
- **Then:** after 5 clears with fewer than 10 bytes read per state, fall back to the Pike VM.

### The DFA filters, the Pike VM locates
- **Alternatives:** a reverse DFA to find where the match starts, as in RE2.
- **Why:** much less code. Texts without a match, the common case in a grep, never reach the slow engine.
- **Cost:** the text around each match is read twice, once by each engine.

### The DFA tells the Pike VM where to start
- **Alternatives:** start the Pike VM where the search started, as the first version did, or build the reverse DFA.
- **Why:** the first benchmark showed kleene losing to `std::regex` on every counting workload, because the Pike VM reread everything between two matches. One more bit in the DFA's key fixes most of that: 4 to 26 times faster on a 2 MB log.
- **Cost:** `fresh` can double the number of DFA states. A pattern such as `.*=`, where some thread always survives, gains nothing.

### Transition rows by byte class, and row offsets as state ids (S1)
- **Alternatives:** 256 entries per state, and states numbered 0, 1, 2.
- **Why:** byte classes make states 8 to 40 times smaller, so far more of them fit in the budget. That alone didn't make ordinary patterns faster. The row offset as id did, by 13 to 52%: each lookup waits for the one before, so saving its multiplication counts for every byte.
- **Cost:** classes are contiguous ranges, as in RE2. `[a-z]` and `[A-Z]` are always different classes, even when no instruction tells them apart from each other.

### Skip to a literal prefix, inside the DFA only (S2)
- **Alternatives:** search for literals anywhere in the pattern, or for a set of words such as `error|timeout`.
- **Why:** a prefix needs a few lines and is always right. Required literals in the middle don't say where the match starts, and sets of words need another algorithm (Aho-Corasick, or SIMD as in Hyperscan).
- **Cost:** patterns that begin with a class or a choice gain nothing. The Pike VM alone doesn't use it; in `Engine::Auto` it starts where the DFA says anyway.

### A workspace per thread: 32 slots, each with its own lock
- **The first version** had one DFA and one mutex per Regex. It was correct, but on `is_match`, 8 threads sharing a Regex got less done in total than one alone (threads_before.csv). A call takes a few hundred nanoseconds, so nearly all the time went into passing the lock from core to core.
- **Now:** a Regex has 32 slots with a DFA, two Pike VMs and a lock each. Threads are numbered, and thread n goes to slot n mod 32. If that slot is busy it takes the next free one, and only waits if all are busy.
- **Alternatives:** `thread_local` caches (they outlive the Regex, and somebody has to clean them up), a list of free workspaces behind one lock (the same bottleneck again), or a lock-free DFA table that all threads share (saves memory, but it is hard to get right, and clearing it is harder).
- **Why:** memory and lifetime are simple: the Regex owns everything. A lock that nobody else wants is cheap.
- **Cost:** up to 8 MB of DFA for each thread that uses the Regex, at most 32 times. Every thread also builds its own states.

### `search` can write into an existing `Match`
- **Alternatives:** only return a new `Match`, or store the groups of small patterns inside it.
- **Why:** the workspaces removed all other allocations, but a new `Match` still needs memory for its groups. With `search(text, match)` a warm search allocates nothing, and `allocation_test` checks that.
- **Result:** together with the workspaces, 6 to 18% faster on the four capture patterns (captures_before.csv, captures_after.csv). Most of the time still goes into the Pike VM, not into `malloc`.
- **Cost:** a second overload.

## Finding all matches

### Two passes, as a fallback
- **The method:** backwards over the text to find out from which instructions a match can still be reached, then forwards with a single thread that always takes the preferred branch that works (Frisch and Cardelli, 2004). [08-find-all.md](08-find-all.md) explains it.
- **Alternatives:** document the quadratic worst case and leave it (RE2 and Rust's `regex` do), or remember for every (instruction, position) pair that it failed (Reps, 1998), or change the semantics to earliest or longest matches, which are easier to find.
- **Why this one:** it keeps the leftmost-first results and the captures, and the backward pass is a lazy DFA, which the project already had.
- **Why not always?** On ordinary patterns it depends (find_all_methods.csv). On five of the seven patterns two passes are faster, by 1.05 to 1.7 times. But they read every byte before they can report anything, so patterns whose literal prefix lets the DFA skip most of the text get 3 to 4 times slower: `Mozilla` and ` 5\d\d `.

### The switch: after reading 4 times the length of the text
- **How:** every search adds up the positions it visited, in the DFA and in the Pike VM. When the sum passes 4 × (length + 1), the two passes do the rest of the text. Matches found so far are kept.
- **Why 4?** Without trouble, the DFA reads the text once and the Pike VM rereads the matches, so the sum stays below 2. A small constant keeps the total linear whatever happens before the switch. The exact value hardly matters.
- **Alternatives:** recognise dangerous patterns in advance. But whether `a.*b|a` is slow depends on the text as well, and measuring can't be wrong.
- **Cost:** a hard case pays for up to 4 readings by the slower engines before it gets the fast method.

### What it costs when it isn't needed
- **Matching:** nothing that can be measured. All 14 ordinary measurements stayed within 7%, some up and some down (normal_before.csv, normal_after.csv; "before" is the version without workspaces).
- **Compiling:** 0.2 to 0.4 microseconds more per pattern, for the workspaces and this together. That is 8 to 36% of a very small number.

### Windows instead of one state per position of the whole text
- **The simple version** stores a state for every position: 4 bytes per remaining byte of the text. And if a hostile pattern needs a new state at nearly every position, each of those takes a bit per instruction and a table row on top. For a pattern of 1000 instructions and a text of 10 MB that would be gigabytes. A memory attack in place of a time attack isn't progress.
- **Now:** windows of up to 64 KB. The first backward pass keeps one set of instructions per window, and the states inside a window are computed when the walk gets there. Large programs get smaller windows, so that the states of one window always fit in about 8 MB.
- **Cost:** the backward pass runs twice on texts that are longer than one window, and there are about 20 more lines of code.

## Linter

### Measure, don't prove
- **Alternatives:** static analysis of the NFA, looking for states that can be reached by two different paths on the same text.
- **Why:** measuring is simple, it produces an attack string that anyone can try, and it needs no theory to believe. The backtracker already counts its steps.
- **Cost:** it can miss attacks. LINEAR means "none found", not "none exists".

### Classify by how the *logarithm* of the growth ratio changes
- **Alternatives:** a fixed limit on steps(2k) / steps(k).
- **Why:** a cubic pattern has a ratio of 8, more than some exponential ones have at the start. For exponential growth the log of the ratio doubles with every doubling of k; for polynomial growth it stays the same. The limit between them is 1.6. Measured values were about 1.9 to 2.0 and at most 1.3.

### The verdict uses whole-text matching
- **Alternatives:** searching anywhere in the text.
- **Why:** a naive search restarts at every position, which alone adds a factor of n. Then even `[a-z]+@` would be flagged. The search cost is still shown in its own column.

### The backtracker has a second rule for empty loops, for the linter only
- **Why:** agreeing with RE2 on captures and imitating the cost of PCRE need different rules. With the RE2-like rule, `(a*)*b` looks harmless, though it is exponential in real engines.
- **Cost:** one more parameter.

### Warnings are checked in PCRE2 by CPU time, not wall-clock time (S5)
- **Alternatives:** wall-clock time, or finding the smallest `match_limit` that is enough.
- **Why:** the first version compared wall-clock times and gave 24 confirmed warnings in one run and 21 in the next, on a laptop in use. CPU time, taking the best of 7 rounds in which the three sizes take turns, gave 24 in all of four runs.

## Benchmarks

### Hard cases run in their own process, with a limit of 5 seconds
- **Alternatives:** run everything inside Google Benchmark.
- **Why:** `std::regex` overflows the stack on long texts and takes the whole process with it. A crash, a timeout or a library's own limit is the result here, so it goes into the CSV as data.

### Hard cases compile a new regex for every measured search
- **Why:** kleene and RE2 build their DFA during the search. Reusing the regex would leave that cost out. Compiling itself isn't timed.
- **Cost:** this is the pessimistic view for a program that reuses a regex, as most do. The ordinary workloads show that side.

### Unequal match counts stop the benchmark
- **Why:** if two libraries find different numbers of matches, they weren't doing the same work, and comparing their times means nothing.

### PCRE2 appears with its default limits and with raised limits
- **Why:** the defaults show what an application gets (an error), the raised limits show what the algorithm costs.
