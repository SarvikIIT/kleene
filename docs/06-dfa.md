# 06: The lazy DFA

Code: `src/dfa.cpp`, engine choice in `src/regex.cpp`. Tests: `tests/dfa_test.cpp`.
Skim first: Cox, [regexp3](https://swtch.com/~rsc/regexp/regexp3.html), "Step 3: Match with a DFA" and the parts on the state cache.

## Its job
It answers one question, *is there a match?*, as fast as possible: one table lookup per byte once it has warmed up. It can't say exactly where the match is or what the groups captured. When the answer is yes, it does give a hint: a position before which no match can start.

## The idea
The Pike VM works out the set of live threads for every byte. Drop the captures, and the next set depends only on two things: the current set and the byte. The same sets keep coming back, so remember them. Each distinct set becomes a **DFA state**, and `next[byte]` is the remembered answer.

Building *all* the states up front is the textbook subset construction, and it can need 2^|program| of them. `a[ab]{8}c` must remember which of the last nine letters were an `a`: hundreds of states. With `{20}`, over a million. So the states are built **lazily**: only when the text actually leads to them. That is at most one new state per byte.

## Data structures
- **`table_`:** one row per state: a number with the state's flags, then the next state for each *byte class* (−1 means "not computed yet"). The flags are `kIsMatch`, `kIsDead`, `kMatchesAtEnd` and `kFresh`.
- **`StateId`:** the index in `table_` where the state's row begins, not a running number. So the next state is `table_[id + 1 + class]`: one addition. Running numbers would need a multiplication for every byte, and each lookup has to wait for the one before.
- **`Key`:** what identifies a state: the sorted list of pcs, plus three bits, `at_pos0`, `fresh` and `after_word_byte`. They are explained below.
- **`ids_`:** a hash map from key to state number, so that each set gets only one state.

## The algorithm
```
id = start state
for each byte:
    if state is_match: yes            (stop early)
    if state is_dead:  no             (anchored pattern that can't match any more)
    id = next[byte], or compute it with step() and remember it
yes if the last state is_match or matches_at_end
```
**`step(state, byte)`** does what the Pike VM does for one byte. It advances each pc that accepts the byte, follows everything that costs nothing (the *epsilon closure*), and adds the start of the program, since a match could begin here. The resulting set is looked up in `ids_`, or becomes a new state.

Priority is irrelevant to a yes/no answer, so the pcs are **sorted**. Two sets that differ only in order become one state.

## Worked trace: `a(b|c)*d` on `abcd`
Consuming instructions: `1: byte 'a'`, `5: byte 'b'`, `7: byte 'c'`, `10: byte 'd'`, `12: match`.

| State | pcs | Reads | Goes to |
|---|---|---|---|
| S0 (start) | {1} | `a` | S1 = {1, 5, 7, 10}, new |
| S1 | {1, 5, 7, 10} | `b` | {1, 5, 7, 10}: that is S1 again |
| S1 | | `c` | S1 again |
| S1 | | `d` | S2 = {1, 12}, new; contains `match` |

pc 1 is in every state, because a new match could start at any position. Only three states were needed. On `abcbcbcbd` there would still be only three, and every further `b` or `c` costs a single lookup.

## Anchors
**`^`** passes only at position 0. So there are two start states: one for position 0, and one for searches that resume later (`find_all`).

**`$`** is harder. When a thread reaches `$`, nobody knows yet whether the text ends here. So the `assert_end` pc **stays in the state** and waits. When a state is created, we also compute what would happen if the text ended right there: let the waiting `$` threads through, and see whether one reaches `match`. That is the flag `matches_at_end`, consulted after the last byte.

**Why the key has an `at_pos0` bit.** Take `$^`. It matches `""` but not `"a"`. At position 0 and at position 1 the set is the same: one thread, waiting at `$`. But if the text ends here, the next instruction is `^`, and that passes only at position 0. Same pcs, different answers, so they must be different states.

**`\b`** is `$` with a twist: it depends on the byte before *and* the byte after. The byte before is part of the key (`after_word_byte`). The byte after isn't known yet, so the thread waits, just like at `$`. When the next byte arrives, `step` first lets the waiting threads through or drops them, and only then advances everybody on that byte.

So a match can be discovered one byte late. `a\b` on `"a "` is only certain once the space has been read. The next state then holds the `match`, although the match itself ended before the space.

Patterns without `\b` pay nothing: for them `after_word_byte` is always false, so there are no extra states.

## Byte classes
For `[a-z]+ing`, the bytes `%` and `&` are interchangeable: no instruction accepts one and not the other. So they can share a column. `find_byte_classes` cuts 0..255 into ranges, starting a new range wherever some instruction accepts a byte but not its neighbour. That pattern needs only 9 classes, so a row has 10 numbers instead of 257:

```
 0..96 | a..f | g | h | i | j..m | n | o..z | 123..255        (9 ranges)
```
The gain is in memory more than in speed. On ordinary patterns the few states fit in the CPU's cache either way. But with many states it decides whether the DFA works at all: `a[ab]{12}c` on 3 MB of text went from 5 cache clears and a fallback to the Pike VM to none (`bench/results/many_states_*.csv`).

## Skipping to a literal
Every match of `Mozilla/\d` begins with `Mozilla/`. The compiler finds this *literal prefix* by following the program from its start until there is a choice or a class. When the DFA is in a `fresh` state, no attempt is running, so it can jump straight to the next place where the prefix occurs. `string_view::find` does that many bytes at a time, much faster than one lookup per byte. If there is no such place, there is no match.

The jump doesn't change the state: before and after it, the only thread is the one waiting for the first byte of the prefix.

## Telling the Pike VM where to start
Suppose a file has a match every few hundred bytes. The DFA races to the next one, but it only says "yes". If the Pike VM then started from where the last search ended, it would read all those bytes again, slowly.

The DFA knows more. When a byte kills every thread, all the attempts that began earlier have failed, so no match can start before the next position. Such a state is marked **`fresh`**, and `search` remembers the last position where it was in one. That position is `earliest`, and the Pike VM begins there.

**Why `fresh` must be part of the key.** Take `a*b`. After reading an `a`, the threads are at `a*` and at `b`. A brand-new attempt is at exactly the same pcs. The sets are equal, but in one case a match may have started earlier, and in the other it can't have. If the two shared a state, the Pike VM could start too late and report a match that begins in the wrong place.

The hint can be too early, never too late. For `.*=`, some thread always survives, so it stays at 0.

Each state costs 4 bytes per byte class, plus 4 bytes per pc in its key. For a program of 100,000 instructions, the keys dominate. So the budget (8 MB for each DFA) counts **bytes**, not states.
- **Over budget:** throw the whole cache away and carry on from the current state. This is simpler than evicting single states, whose numbers may sit in other states' tables.
- **Clearing too often:** after 5 clears in one search, if fewer than 10 bytes were read per state built, the DFA costs more than it saves. It gives up, and the Pike VM does the search. The result is the same, and still linear.

## Which engine runs when (`Engine::Auto`)
- **`is_match`:** the DFA alone.
- **`search`, `find_all`, `count_all`:** the DFA first. If it says no, done. If yes, the Pike VM finds the bounds and captures, starting at `earliest`.
- **`full_match`:** the Pike VM, on the wrapped program.

On texts that rarely match, such as grepping a log, nearly all the work is done by the DFA.

## Complexity
- **Time:** O(|text|) when the states are cached. A new state costs O(|program|), and there is at most one per byte, so the worst case is O(|program| × |text|), like the Pike VM. (Sorting the key adds a log factor to building a state.)
- **Space:** bounded by the budget.

## Questions and answers
**Why build it lazily?** The full DFA can be exponentially large. The text visits only a tiny part of it.

**What happens when the cache fills up?** It is cleared, and the search continues from the current state. If that keeps happening, the Pike VM takes over.

**Why can't the DFA report captures?** A state is a *set* of pcs. It has forgotten how each thread got there.

**Could it at least find where the match ends?** Yes, by continuing after the first match state. Finding where it *starts* needs a second DFA for the reversed pattern, run backwards from the end. RE2 does that; kleene doesn't.

**Is it thread-safe?** A `LazyDFA` alone isn't: its cache changes during a search. A `Regex` is, because every thread gets a workspace of its own, with its own DFA (`src/workspace.h`). The first version had one DFA behind one mutex, and more threads made it *slower*. (`bench/results/threads_before.csv` and `threads_after.csv`)

**Why not start the Pike VM at the beginning of the text?** That was the first version. Counting matches in a 2 MB log ran at 7 to 46 MB/s, slower than `std::regex`. With the hint it runs at 129 to 362 MB/s. (`bench/results/handover_before.csv` and `handover_after.csv`)

**Why not one table column per byte?** It is simpler, but most bytes behave alike. Sharing columns makes the states of ordinary patterns 8 to 40 times smaller.

**When does the literal search not help?** When the pattern starts with a class or a choice, or when the literal is so common that the search stops all the time.
