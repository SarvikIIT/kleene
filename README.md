# kleene

A regex engine in C++20 that takes linear time in the length of the text for every pattern, including [finding all matches](#all-matches-in-linear-time). It has no dependencies, is checked against Google's RE2 on random patterns, and comes with a linter that finds patterns which can hang *other* engines.

```cpp
#include "kleene/regex.h"

kleene::Regex date(R"((\d{2})/(\w{3})/(\d{4}))");
if (auto match = date.search("[02/Jul/2019:13:42:00]")) {
    // match->whole is [1, 12), match->groups[1] is the day
}
```

## Why: one regex, 27 minutes
On 2 July 2019, a new firewall rule took Cloudflare's network down. From [their postmortem](https://blog.cloudflare.com/details-of-the-cloudflare-outage-on-july-2-2019/):

> the real story of how the Cloudflare service went down for 27 minutes is much more complex than “a regular expression went bad”

> The following graph shows CPUs dedicated to serving HTTP/HTTPS traffic spiking to nearly 100% usage across the servers in our network.

> a leader in our Solutions Engineering group told me we had lost 80% of our traffic

Among the causes they list:

> The regular expression engine being used didn’t have complexity guarantees.

The rule contained `.*(?:.*=.*)`. A backtracking engine tries every way of dividing the text between the two `.*`, so ten times the text takes a hundred times as long. kleene follows all the alternatives at once and reads the text only once.

![Time for one search against text length, for Cloudflare's pattern](bench/results/cloudflare.png)

Left and middle: text that matches, for the critical part and for the complete, unaltered rule. Right: text that doesn't match. The scales are logarithmic, and a steeper line means faster growth.
- Backtrackers (`std::regex`, PCRE2 and kleene's own, included for comparison) grow quadratically when there is a match. Without one, `std::regex` grows cubically. Some runs end in a crash, a timeout or the library's own limit.
- kleene and RE2 stay flat on the left because they can stop at the first `=`: the question here is only *whether* there is a match. `kleene-pike` also finds *where* it is, so it reads everything, and is linear.
- PCRE2 is the fastest on the right. It checks first whether the `=` that every match needs occurs at all. That is a good trick, but it depends on the pattern and isn't a guarantee.

Measured growth, as the exponent k in time ~ n^k (1 is linear, 2 is quadratic), fitted for n ≥ 1000:

| | kleene | kleene-pike | re2 | pcre2-jit | std::regex |
|---|---:|---:|---:|---:|---:|
| critical part, match | 0.01 | 1.00 | 0.01 | 1.99 | 2.01, then a crash at n = 100,000 |
| full rule, match | -0.01 | 0.99 | -0.01 | 1.99 | can't compile it (rejects the literal `{}`) |
| critical part, no match | 0.96 | 1.01 | 0.91 | 0.39 (looks for `=` first) | 4.4 s at n = 1,000, then timeout and crash |

The classic exponential case, `(a?){n}a{n}` on n letters:

![Time against n for the exponential pattern](bench/results/exponential.png)

### The same steps, counted
The postmortem counts the steps of Perl's engine. kleene's backtracker counts its own VM instructions, so the exact numbers differ, but the growth is the same. The Pike VM runs the same program without backtracking.

| Pattern | Text | Postmortem (Perl) | kleene backtracker | kleene Pike VM |
|---|---|---:|---:|---:|
| `.*.*=.*` | x=x | 23 | 40 | 54 |
| `.*.*=.*` | x=xx | 33 | 61 | 71 |
| `.*.*=.*` | x=xxx | 45 | 86 | 88 |
| `.*.*=.*` | x= and 20 x | 555 | 1,123 | 377 |
| `.*.*=.*` | 20 x without = | 4,067 | 7,546 | 229 |
| `.*.*=.*;` | x=x | 90 | 121 | 53 |
| `.*.*=.*;` | x= and 20 x | 5,353 | 10,001 | 376 |

## How it works
```
 pattern ──> parser ──> AST ──> compiler ──> program (a list of NFA instructions)
                                                │
                 ┌──────────────────────────────┼────────────────────────────┐
                 v                              v                            v
             lazy DFA                        Pike VM                    backtracker
      "is there a match, and         where is it, and what        the classic approach,
       where can it start?"          did the groups capture?      for comparison and for
         one lookup per byte        all threads in lockstep       the linter's measurements
```
The Pike VM turns every alternative into a thread, and all threads read the text together. Two threads at the same instruction and position have the same future, so only the first one is kept. That bounds the work by |program| × |text|. Threads stay in order of preference, which is why greedy and lazy repetition and capture groups give the same results as in Perl and RE2.

The lazy DFA turns each set of threads into one state, built the first time it is needed and kept in a cache of at most 8 MB. If the cache keeps overflowing, the Pike VM takes over.

For finding all matches, one search per match can end up reading the text many times. When that starts to happen, a backward pass works out from which positions a match can still be reached, and a single thread then walks forwards without ever going back.

## All matches in linear time
Linear time for one search doesn't make *finding all matches* linear. There is one search per match, and each may read to the end of the text before it settles for a short one. The documentation of [Rust's `regex`](https://docs.rs/regex/latest/regex/#iterating-over-matches), another linear-time engine, warns about it: "the worst case time complexity for iterators is `O(m * n^2)`".

Counting the matches of `a.*b|a` in n letters `a` shows it. Every search looks for a `b` as far as the end:

![Time to count all matches against n](bench/results/count_all.png)

| n | std::regex | pcre2 | pcre2-jit | re2 | kleene, one search per match | kleene now |
|---:|---:|---:|---:|---:|---:|---:|
| 1,000 | 14 ms | 3.9 ms | 0.2 ms | 0.8 ms | 15 ms | 0.2 ms |
| 10,000 | 1,409 ms | 355 ms | 17 ms | 66 ms | 1,451 ms | 2.0 ms |
| 100,000 | crash | > 5 s | 1,633 ms | > 5 s | > 5 s | 19 ms |
| 1,000,000 | crash | > 5 s | > 5 s | > 5 s | > 5 s | 199 ms |
| 10,000,000 | crash | not tried | > 5 s | not tried | not tried | 2,030 ms |

Ten times the text takes kleene ten times as long, and all the others about a hundred times. An engine that needed more than 5 seconds twice wasn't tried on longer texts. ([before](bench/results/count_all_before.csv), [after](bench/results/count_all_after.csv))

kleene starts with one search per match and counts the bytes read. After 4 times the length of the text, it changes to the two-pass method for the rest. Ordinary patterns never get that far. Using two passes for them as well would be up to 1.7 times faster on five of the seven patterns below, but 3 to 4 times slower on the two that start with fixed text ([find_all_methods.csv](bench/results/find_all_methods.csv)). This is a known technique (Frisch and Cardelli, 2004), but as far as I know, mainstream engines don't use it for this. [docs/08-find-all.md](docs/08-find-all.md) explains it with a worked trace.

## Results on ordinary patterns
A synthetic 50 MB web server log, in MB/s: median of 10 runs, higher is better. Intel Core i7-13700HX, WSL2 (kernel 6.18), g++ 15.2 with `-O2`, RE2 20250805, PCRE2 10.46.

### Does each line match? (what grep does)

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| literal | 191 | 5,303 | 2,097 | 3,324 | 4,137 |
| ipv4 | 575 | 3,852 | 2,121 | 1,804 | 3,517 |
| api_call | 61 | 645 | 910 | 741 | 2,149 |
| ten_words | 27 | 506 | 832 | 130 | 819 |
| ing_words | 81 | 505 | 790 | 656 | 2,675 |
| status_5xx | 131 | 1,425 | 1,199 | 543 | 5,744 |
| date | 436 | 1,889 | 1,670 | 523 | 5,535 |

### How many matches are in the file?

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| literal | 150 | 1,185 | 2,134 | 3,556 | 6,579 |
| ipv4 | 67 | 141 | 478 | 154 | 981 |
| api_call | 45 | 206 | 686 | 709 | 2,107 |
| ten_words | 24 | 215 | 764 | 101 | 775 |
| ing_words | 70 | 296 | 639 | 112 | 1,513 |
| status_5xx | 128 | 1,584 | 2,028 | 602 | 16,260 |
| date | 100 | 190 | 527 | 155 | 2,669 |

![Throughput for each pattern and library](bench/results/throughput.png)

Compared with the others:
- Against `std::regex`, kleene is faster on all 14 measurements, by a factor of 1.9 to 28. These cover yes/no and counting, not capture groups.
- Against RE2, kleene is slower on 10 of 14: on every counting test (by 1.3 to 3.6 times) and on three of the line tests (by 1.4 to 1.6 times). It is ahead on the other four, where the pattern starts with fixed text or the match comes early in the line.
- PCRE2 with its JIT is the fastest on 11 of 14. kleene is on two, RE2 on one. Backtracking is only slow in the bad cases.

### Where is the first match, with all its groups?
This is what a log parser needs, and it is kleene's weak side. In nanoseconds per line, lower is better:

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| `(\d+)\.(\d+)\.(\d+)\.(\d+)` | 314 | 1,244 | 179 | 124 | 59 |
| `(\d{2})/(\w{3})/(\d{4})` | 457 | 687 | 176 | 366 | 36 |
| `(GET\|POST\|PUT\|DELETE) /api/(\w+)` | 2,333 | 699 | 217 | 197 | 75 |
| `(GET\|POST\|PUT\|DELETE) (\S+) HTTP/(\d)\.(\d)` | 1,583 | 2,838 | 333 | 161 | 94 |

Here kleene is slower than `std::regex` on three of the four patterns, and 3 to 9 times slower than RE2 on all of them. Captures always need the Pike VM, which copies every thread's positions as it goes. ([captures_after.csv](bench/results/captures_after.csv))

### Do threads help?
Millions of `is_match` calls per second, for all threads together:

| threads | first version: one lock per Regex | now: a workspace per thread |
|---:|---:|---:|
| 1 | 2.8 | 2.9 |
| 2 | 1.4 | 5.8 |
| 4 | 1.1 | 11.2 |
| 8 | 1.1 | 10.9 |

With one lock, 8 threads got less than half as much done as one. ([before](bench/results/threads_before.csv), [after](bench/results/threads_after.csv))

Why RE2 is faster at counting: it finds the start of a match with a second DFA that runs backwards, where kleene uses the slower Pike VM. And it has had many years of tuning.

Three steps made the difference in kleene (one run each, in [stretch_stages.csv](bench/results/stretch_stages.csv)): sharing table columns between bytes that behave alike and dropping a multiplication from each lookup (13 to 52% faster), and jumping straight to a pattern's literal prefix (up to 8 times faster for the patterns that have one).

All libraries must report the same number of matches, or the benchmark aborts. The p90 values and the compile times are in [bench/results/tables.md](bench/results/tables.md), the raw data in [normal.csv](bench/results/normal.csv) and [pathological.csv](bench/results/pathological.csv).

A note on the measurements: they were made inside WSL2 on a laptop that was in use, pinned to one core. Single results moved by up to about 40% between two complete runs, but which library was faster than kleene was the same in both. Use them to compare the libraries with each other, not with other machines.

## What it supports
| Supported | |
|---|---|
| Literals and escapes | `a` `\.` `\n` `\t` `\r` `\f` `\v` `\x41` |
| Classes | `.` `[a-z]` `[^0-9]` `\d` `\w` `\s` `\D` `\W` `\S` |
| Repetition, greedy and lazy | `*` `+` `?` `{n}` `{n,}` `{n,m}`, and with `?` after them |
| Groups and alternation | `(...)` `(?:...)` `a\|b` |
| Anchors and word boundaries | `^` `$` (start and end of the text) `\b` `\B` |
| Ignoring case (ASCII) | `(?i)` `(?i:...)` `(?-i)` |

| Not supported | Why |
|---|---|
| Backreferences `\1` | Not regular. No known algorithm matches them in guaranteed linear time. |
| Lookahead, lookbehind, atomic groups | They don't fit simulation in lockstep. |
| Named groups, POSIX classes, flags other than `i` | Possible, but not built. |
| Unicode | Patterns and texts are bytes. `.` matches one byte. |

Everything unsupported is rejected with an error that says why. Nothing is silently misread. Counts are limited to 1000 (as in RE2) and nesting to 1000 groups.

## Build and run
Needs CMake 3.25, Ninja and a C++20 compiler. RE2 and PCRE2 are optional, for the comparison tests and the benchmarks (Ubuntu: `sudo apt install pkg-config libre2-dev libpcre2-dev`).

```
cmake --preset release && cmake --build --preset release && ctest --preset release
```

`kgrep` prints the lines that match:
```
$ ./build/release/kgrep '(GET|POST) /api/\w+' access.log
```
`klint` attacks a pattern and shows the evidence:
```
$ ./build/release/klint '(a+)+b'
pattern:  (a+)+b
verdict:  EXPONENTIAL
attack:   "" + "a" * k + "x"
cause:    nested repeats: '(a+)+' at offset 0 contains 'a+' at offset 1, so a run of 'a' can be split between them in many ways

     k   steps (whole text)   steps (search anywhere)
     4                  108                       200
     8                 1788                      3544
    16               458748                    917432
    32          > 100000000               > 100000000
```
`kdump` shows what a pattern compiles to:
```
$ ./build/release/kdump 'a|b'
AST (0 capturing groups)
alt
  'a'
  'b'

Program (7 instructions)
0: save 0
1: split 2, 4
2: byte 'a'
3: jmp 5
4: byte 'b'
5: save 1
6: match
```

To repeat the benchmarks (under 10 minutes; needs matplotlib and pandas for the plots):
```
bench/run_all.sh
```

## Testing
- Against RE2. Random patterns and texts go to both engines, and the bounds, the captures, all matches and yes/no must agree. `ctest --preset differential` runs 200,000 pairs. A mismatch is shrunk to a minimal example. This found a compiler bug that every hand-written test had missed.
- Fuzzing. A libFuzzer target feeds raw bytes to the parser and checks that all engines agree: `cmake --preset fuzz && cmake --build --preset fuzz`, then `./build/fuzz/fuzz_engines -max_total_time=60 -dict=tests/fuzz.dict`. Needs clang.
- Linearity. The tests count VM steps instead of measuring time, and require at most a constant × |program| × |text|. That covers `find_all` as well. In the comparison with RE2, each of its two methods is also forced.
- Sanitizers. The debug preset runs everything under AddressSanitizer and UndefinedBehaviorSanitizer.

In rare cases with nested empty loops, RE2 gives two different answers for equivalent patterns. The test accepts kleene's answer only if RE2 gives the same one for the fully grouped form ([details](docs/decisions.md)).

## Limitations
- RE2 is still faster on most ordinary patterns, above all when every match has to be found.
- Every thread that uses a Regex has its own DFA cache, of up to 8 MB. More than 32 threads at once have to wait for each other.
- The linter can miss attacks. It measures; it doesn't prove. LINEAR means that no attack was found.

Next steps would be a reverse DFA to find where matches begin, and a fast search for sets of words such as `error|timeout`.

## Documentation
[docs/01-theory.md](docs/01-theory.md) covers the theory, and there is one page per module (parser, compiler, backtracker, Pike VM, DFA, linter, linear `find_all`). [docs/decisions.md](docs/decisions.md) records why things are the way they are.

## References
- Russ Cox: [Regular Expression Matching Can Be Simple And Fast](https://swtch.com/~rsc/regexp/regexp1.html), [the Virtual Machine Approach](https://swtch.com/~rsc/regexp/regexp2.html), [in the Wild](https://swtch.com/~rsc/regexp/regexp3.html)
- John Graham-Cumming: [Details of the Cloudflare outage on July 2, 2019](https://blog.cloudflare.com/details-of-the-cloudflare-outage-on-july-2-2019/)
- Ken Thompson: "Regular Expression Search Algorithm", CACM 11(6), 1968
- Alain Frisch, Luca Cardelli: ["Greedy Regular Expression Matching"](https://doi.org/10.1007/978-3-540-27836-8_53), ICALP 2004
- Preston Briggs, Linda Torczon: "An Efficient Representation for Sparse Sets", ACM LOPLAS 2(1-4), 1993
- [RE2 syntax](https://github.com/google/re2/wiki/Syntax)
