# 08: Finding all matches in linear time

Code: `src/two_pass.cpp`, and `for_each_match` in `src/regex.cpp`. Tests: `tests/two_pass_test.cpp`.
Read first: [05-pikevm.md](05-pikevm.md) and [06-dfa.md](06-dfa.md).

## The problem
One search is linear. But `find_all` runs one search per match, and a single search may read to the end of the text before it settles for a short match.

Take `a.*b|a` on `aaaa…`. The first alternative is preferred, so the search has to look for a `b`. Only at the end of the text is it sure that there is none, and it returns one `a`. The next search does it all again. With n matches that read up to n bytes each, that is **O(n²)**.

This is a known gap in linear-time engines. The documentation of [Rust's `regex`](https://docs.rs/regex/latest/regex/#iterating-over-matches) says it openly: "the worst case time complexity for iterators is `O(m * n^2)`". RE2 shows the same growth in our measurements.

## The one idea
The searches reread the text because they don't know the future. So work out the future first:

1. **Backwards:** for every position, find the instructions from which a match *can still be reached*. Call them **live**.
2. **Forwards:** follow a single thread. At a `split`, take the preferred branch if it is live, otherwise the other one.

The second step never has to change its mind, so it never reads anything twice. The scheme is that of Frisch and Cardelli, [Greedy Regular Expression Matching](https://doi.org/10.1007/978-3-540-27836-8_53) (ICALP 2004). It is a known technique; as far as we know, RE2, PCRE2 and Rust's `regex` don't use it for finding all matches.

## Worked trace
`a.*b|a` on `abaa`:
```
0: save 0        3: split 4, 6     6: byte 'b'     9: save 1
1: split 2, 8    4: class [^\n]    7: jmp 9       10: match
2: byte 'a'      5: jmp 3          8: byte 'a'
```
**Backwards.** A `byte` is live if it accepts the next byte and the instruction after it is live one position further on. Everything that leads to a live instruction without a byte is live too.

| position | next byte | live | does a match start here? (is 0 live?) |
|---:|---|---|---|
| 4 | end | 7, 9, 10 | no |
| 3 | `a` | 0, 1, 7, 8, 9, 10 | yes |
| 2 | `a` | 0, 1, 7, 8, 9, 10 | yes |
| 1 | `b` | 3, 5, 6, 7, 9, 10 | no |
| 0 | `a` | 0, 1, 2, 3, 4, 5, 7, 8, 9, 10 | yes |

**Forwards.**
- Position 0: the split at 1 prefers 2, and 2 is live. Read `a`. At position 1, the split at 3 prefers 4, but 4 isn't live there, so take 6. Read `b`. Then 7, 9, 10: a match, `[0, 2)`.
- Position 2: the split at 1 prefers 2, but 2 isn't live: there is no `b` ahead. **Here an ordinary search would have to read to the end to find that out.** Take 8. A match, `[2, 3)`.
- Position 3: the same, `[3, 4)`.

## Why it finds the same matches as the other engines
- **The same start:** the leftmost match begins at the first position from which a match can be reached. That is what "0 is live" means.
- **The same path:** a backtracker tries the branches in order of preference, and keeps the first one that leads to a match. "Leads to a match" is exactly "live". The walk asks before it goes, where the backtracker goes and comes back.
- **Empty loops** are the one complication. In `(|a)*`, a live branch can lead back to an instruction where the walk has already been at this position. The rule is that of the other engines: never the same pc twice at one position. So the walk keeps a `visited` set and a small stack to take the next best branch, and undoes the captures of the detour.

Random tests compare this method with RE2 as well, not only with our own engines.

## The backward pass is a lazy DFA
The live set at one position depends only on the live set after it and the byte in between. So the sets are cached as DFA states, exactly as in [06-dfa.md](06-dfa.md), and most positions cost one table lookup. Two details:
- **`\b`** needs the byte before the position, which a backward pass hasn't read yet. It looks one byte ahead (to the left), and patterns with `\b` have two table columns per byte class.
- **`^` and `$`** can only hold at the two ends of the text. Those two positions are computed directly and don't go into the table.

## Memory: windows
The walk has to know the state at every position. That is 4 bytes per byte of text, so 40 MB for a text of 10 MB. Worse, a hostile pattern can need a *new* state at nearly every position, and then the states are what fills the memory.

So the text is cut into windows of up to 64 KB:
- The first backward pass goes through the whole text, but keeps only one live set per window: the one just behind it.
- When the walk enters a window, the states inside it are computed again, starting from that set.

This reads the text backwards twice. In return, what has to be kept is:
- the states of one window: 4 bytes per position, so 256 KB,
- the cache of states, which is emptied between two windows when it has grown past 8 MB,
- one bit per instruction and window. That is next to nothing for ordinary patterns, and about 20 bytes per byte of text for the largest possible program (100,000 instructions), whose windows are much smaller.

## When it is used
One search per match has three advantages: it can skip to fixed text such as `Mozilla`, it finds the first match without reading to the end, and it needs no memory per position. So `find_all` and `count_all` start that way and count the bytes that their searches read. Once that exceeds **4 times the length of the text**, the two passes take over from the current position. Ordinary patterns read the text once or twice and never get there.

## Complexity
- **Time:** O(|program| × |text|) for *all* matches together. Before the switch at most 4 times the text is read, plus one last search. Then two backward passes, and a walk that handles each position of the text at most once per match it belongs to, which is once.
- **Space:** O(|program| × |text| / window size) for the sets, plus the states of one window, plus a cache of about 8 MB.

## Questions and answers
**Isn't finding all matches linear if each search is linear?** No. There can be n matches, and each search may read the whole rest of the text.

**Why not simply remember where searches failed?** That works too: Reps did it for tokenizers in 1998. One bit for every (state, position) pair says "nothing better from here". The backward pass computes the same knowledge once, in order, and also gives captures.

**Why does it have to run backwards?** Whether a match can be reached from here depends on what follows. Backwards, that is already known.

**Why isn't this the only method?** It has to read the whole text before it can report the first match, and it can't skip. For a pattern with a literal prefix it is 3 to 4 times slower (see [decisions.md](decisions.md)).

**Could a match be reported while the text is still arriving?** Not with this method: it starts at the end.

**Is `search` faster this way?** It isn't used there. One search is linear anyway, and usually ends long before the end of the text.
