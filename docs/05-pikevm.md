# 05: The Pike VM

Code: `src/pikevm.cpp`, `src/sparse_set.h`. Tests: `tests/pikevm_test.cpp`, `tests/linear_time_test.cpp`.
Read first: Cox, [regexp2](https://swtch.com/~rsc/regexp/regexp2.html), "Pike's Implementation" and "Ambiguous Submatching".

## Its job
It runs the same Program as the backtracker, but all paths at once. It reads the text exactly once, never goes back, and still reports the match and captures that a backtracker would find. This is the engine behind the linear-time guarantee.

## The one idea
What a thread does next depends only on its pc and the position in the text. So if two threads are at the same pc at the same position, their futures are identical, and one of them can be dropped. That leaves at most |program| threads per position:

> work ≤ |program| × (|text| + 1), up to a constant

The backtracker lacks only this observation.

## Data structures
- **Thread:** a pc plus its own copy of the capture slots.
- **`ThreadList`:** the threads waiting at one position, **in priority order**. There are two lists: `current_` (this position) and `next_` (the one after).
- **`visited`:** a sparse set of every pc reached at this position. See below.
- **`caps_`, `stack_`:** scratch space for `add_thread`.

## The algorithm
```
current = threads reachable from the start, before reading anything
for each position, including the end of the text:
    for each thread in current, highest priority first:
        Match       -> remember its captures; drop all threads after it
        Byte/Class  -> if it accepts the next byte, add_thread(next, pc + 1)
    if nothing has matched yet: add_thread(next, start)      a match could start here too
    swap current and next
```

### `add_thread`: follow everything that costs nothing
`split`, `jmp`, `save` and the assertions don't consume a byte, so they are followed at once. Only `byte`, `class` and `match` are stored. It is a depth-first walk with an explicit stack, and two details matter:

1. **Push `y` before `x`.** The stack is last-in, first-out, so x comes off first and everything reachable from x enters the list before anything from y. Swapping the two lines would silently turn greedy into lazy.
2. **`save` pushes a `Restore` below its continuation.** The new value holds for everything after the save, and is undone before a branch further down the stack is explored.

### `visited` covers every pc, not only the stored ones
If a pc has been reached at this position before, stop. This single check does two jobs:
- **Linearity.** Each pc is handled at most once per position.
- **Termination.** In `(a*)*` you can go round the outer loop without consuming a byte. If only stored threads were marked, `add_thread` would loop forever between the splits.

The first thread to reach a pc is also the one with the highest priority, so dropping the later one never loses the right answer. This is also why the compiler treats nullable stars specially (see 03-compiler.md).

### The sparse set
`visited` is cleared once per input byte, so clearing must be cheap. A sparse set does insert, lookup and clear in O(1) using two arrays. A value v is a member only if `dense[sparse[v]] == v` and that index is below the size. Clearing sets the size to 0. The stale entries fail the check.

## Leftmost-first, without backtracking
The order of the list *is* the priority.
- **Within one start:** `add_thread` explores the preferred side of a split first.
- **Between starts:** a new start is added at the end of the list, so earlier starts win.
- **On `Match`:** lower-priority threads are dropped at once. Higher-priority ones are still running, and if one of them matches later, it overwrites the result. That is how greedy `a*` keeps extending its match.

## Worked trace: `a(b|c)*d` on `abcd`
```
 0: save 0         4: split 5, 7      8: save 3        12: match
 1: byte 'a'       5: byte 'b'        9: jmp 2
 2: split 3, 10    6: jmp 8          10: byte 'd'
 3: save 2         7: byte 'c'       11: save 1
```
Each row is `current` *before* the byte is read. Captures are `[slot0 slot1 | slot2 slot3]`, with `-` for unset. (This is the engine's real output.)

| Position | Next byte | Threads, highest priority first |
|---|---|---|
| 0 | `a` | pc1 `[0 - \| - -]` |
| 1 | `b` | pc5 `[0 - \| 1 -]`, pc7 `[0 - \| 1 -]`, pc10 `[0 - \| - -]`, pc1 `[1 - \| - -]` |
| 2 | `c` | pc5 `[0 - \| 2 2]`, pc7 `[0 - \| 2 2]`, pc10 `[0 - \| 1 2]`, pc1 `[2 - \| - -]` |
| 3 | `d` | pc5 `[0 - \| 3 3]`, pc7 `[0 - \| 3 3]`, pc10 `[0 - \| 2 3]`, pc1 `[3 - \| - -]` |
| 4 | end | pc12 `[0 4 \| 2 3]`, pc1 `[4 - \| - -]` |

How to read it:
- **Position 1.** After `a`, the star's split goes to its body first (pc5 and pc7, group start = 1), then to the exit (pc10, group unset: zero iterations so far). Last comes pc1, a fresh attempt that starts at 1.
- **Position 2.** Only pc5 accepted `b`. It ran `jmp 8`, `save 3` (group end = 2), then the loop again. In pc5 and pc7 slot 2 is already 2 (a new iteration began) while slot 3 is still the old end. pc10 has the completed iteration, `1 2`.
- **Position 3.** Only pc7 accepted `c`. Now pc10 waits for `d` with the group at `2 3`.
- **Position 4.** pc10 accepted `d`. pc12 is `match`: whole match `[0,4)`, group 1 = `[2,3)`, the *last* iteration.

Four stored threads at most, whatever the length of the text.

## Complexity
- **Time:** O(|program| × |text|) thread steps. Each stored thread also copies its captures, so the full bound has a factor of num_slots.
- **Space:** O(|program| × num_slots), independent of the text.

`(a?){n}a{n}` on n a's, in steps (the program grows with n too, so about ×4 per doubling is expected):

| n | Backtracker | Pike VM |
|---|---|---|
| 8 | 2,557 | 452 |
| 16 | 917,501 | 1,668 |

## Edge cases
- **End of text.** The loop also runs at position |text|. No byte is left, but a thread may be at `match`.
- **Anchored patterns.** If every match must start at 0, a search from a later position returns at once, and no fresh threads are added.
- **`^` and `$`** are checked against the whole text. `find_all` passes a start position, never a slice, because in a slice `^` would match in the middle.
- **`\b` and `\B`** need the bytes on both sides. The VM can look at both, since it has the whole text (`at_word_boundary` in `program.h`).

## Questions and answers
**Where exactly does linearity come from?** From `visited`: at most |program| pcs per position, each handled once.

**Why does each thread copy its captures?** Threads that split go on to record different positions. With shared storage, one would overwrite the other's.

**Isn't that copying expensive?** Yes, it is the main cost. That is why a DFA, which has no captures, is run first when one is available.

**Dropping a duplicate thread could lose captures. Why is that fine?** The first thread to arrive has higher priority. A backtracker would have tried it first, and both have the same future, so the dropped one could never have won.

**Why keep going after a match?** Threads ahead of it in the list are preferred. If one of them matches later, that is the right answer.

**What if you forgot `visited` for `split`?** `(a*)*` would hang.

**Could you have the start loop as a `.*?` in front of the program?** Yes, it is equivalent. Adding a thread per position avoids changing the program, and is easy to switch off after a match.
