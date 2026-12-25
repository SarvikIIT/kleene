# 04: The backtracker

Code: `src/backtrack.cpp`. Tests: `tests/backtrack_test.cpp`.

## Its job
It runs a Program the way PCRE, Perl and `std::regex` do: one path at a time, depth-first, going back on failure. It is here to be *bad* in a measurable way. It runs exactly the same Program as the Pike VM, so any difference in cost comes from the strategy alone.

## Data structures
- **`frames_`**: an explicit stack of work left for later. A frame is one of:
  - `Branch(pc, pos)`: an untried alternative of a split.
  - `Restore(index, old value)`: undo a change to `state_`.
- **`state_`**: everything about the current path that must be undone on backtracking. First the capture slots, then one entry per pc: the position at which this path last passed that split.

## The algorithm
1. Push `Branch(start, pos)`.
2. Pop a frame. A `Restore` undoes one change. A `Branch` is run forward:
   - `byte` / `class`: consume a byte or fail.
   - `split x, y`: push `Branch(y)`, continue at x. **This is where priority comes from:** x is explored completely before y is touched.
   - `save`: push a `Restore` with the old value, then overwrite.
   - `match`: success.
3. On failure, go back to step 2. When the stack is empty, there is no match from this start position, so try the next one.

**Why `Restore` frames work:** the stack is last-in, first-out. A change made after a branch point lies above that branch on the stack, so it is always undone before the branch is resumed.

## Worked trace: `a|ab` followed by `c`, on `abc`
Pattern `(?:a|ab)c`:
```
0: save 0    1: split 2, 4    2: byte 'a'    3: jmp 6
4: byte 'a'  5: byte 'b'      6: byte 'c'    7: save 1    8: match
```
| Step | pc | pos | What happens | Branches waiting |
|---|---|---|---|---|
| 1 | 0 | 0 | slot 0 = 0 | |
| 2 | 1 | 0 | split: go to 2, leave 4 for later | (4, 0) |
| 3 | 2 | 0 | `a` matches | (4, 0) |
| 4 | 3 | 1 | jump to 6 | (4, 0) |
| 5 | 6 | 1 | want `c`, see `b`: **fail** | (4, 0) |
| 6 | 4 | 0 | back to the waiting branch: `a` matches *again* | |
| 7 | 5 | 1 | `b` matches | |
| 8 | 6 | 2 | `c` matches | |
| 9–10 | 7, 8 | 3 | slot 1 = 3, match `[0,3)` | |

Step 6 re-reads a byte that step 3 already read. That re-reading, compounded, is the whole problem.

## Why it is exponential
Take `(a?){n}a{n}` on n a's. The only match has every `a?` empty. But greedy tries "take an a" first at each of the n choices, and only finds out at the end that too few a's are left. It explores about 2^n combinations:

| n | Steps | Growth |
|---|---|---|
| 4 | 125 | |
| 8 | 2,557 | × 20 |
| 12 | 49,149 | × 19 |
| 16 | 917,501 | × 19 |

(Every row adds 4 to n, and 2^4 = 16.) Yet there are only |program| × (n + 1) distinct (pc, position) pairs. The backtracker visits the same pairs again and again, because it doesn't notice that it has been there before. The Pike VM is the same machine with that one thing fixed.

## The Cloudflare pattern
`.*.*=.*` isn't exponential but polynomial, and that was enough. Two adjacent `.*` can share the text in about n²/2 ways, and an unanchored search repeats that from each of n start positions.

| Pattern | Input | Postmortem (Perl debugger steps) | This engine (VM instructions) | Ratio |
|---|---|---|---|---|
| `.*.*=.*` | `x=` + 20 x | 555 | 1,123 | 2.0 |
| `.*.*=.*` | 20 x, no `=` | 4,067 | 7,546 | 1.9 |
| `.*.*=.*;` | `x=` + 20 x | 5,353 | 10,001 | 1.9 |

The units differ (a VM instruction isn't a Perl step), so the absolute numbers shouldn't match. The near-constant ratio shows the same growth.

## Empty loops
`(a*)*` can go round its outer loop without consuming anything, forever. The fix: a split that this path already passed *at the same position* fails. This is **not** memoization. It looks only at the current path and is undone on backtracking. Two different paths may still visit the same (pc, position), so the blow-up remains.

## Complexity
- **Time:** O(2^n) in the worst case. A step limit stops runaway searches and reports it, rather than claiming "no match".
- **Space:** O(length of the current path).

## Questions and answers
**Why do real engines still use this?** Backreferences and lookaround are easy to add, captures are free, and typical patterns are fast.

**Why an explicit stack?** The depth grows with the text. Recursion would overflow the C++ stack.

**Could you make it linear?** Yes: remember every (pc, position) already tried, at |program| × |text| bits. RE2 does that for small inputs (BitState). It is left out here on purpose.

**What is the difference between exponential and the Cloudflare case?** Cloudflare's pattern was polynomial, roughly cubic when unanchored. At 20 characters it is harmless. At thousands of characters, on every request, it is an outage.
