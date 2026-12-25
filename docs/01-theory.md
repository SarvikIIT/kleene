# 01: Theory

What you need to know before reading the code. Read Cox's [regexp1](https://swtch.com/~rsc/regexp/regexp1.html) first; this is the short version, tied to this project.

## Regular languages
A *regular language* is a set of strings that can be built from single characters with three operations: **sequence** (`ab`), **choice** (`a|b`) and **repetition** (`a*`). Everything else kleene supports is shorthand: `a+` is `aa*`, `a?` is `a|` (a or nothing), `[a-c]` is `a|b|c`.

Kleene's theorem says that these are exactly the languages a machine with a **fixed number of states** can recognize. That is the property the whole project rests on.

## NFA and DFA
A *finite automaton* reads the text one character at a time and is always in some state.

- **DFA** (deterministic): exactly one next state for each character. Running it is one table lookup per character.
- **NFA** (nondeterministic): there may be several next states, and free moves (**ε**) that read nothing. The text matches if *some* path ends in the accepting state.

They recognize the same languages. An NFA is small and easy to build from a pattern. A DFA is fast to run but can be exponentially larger.

## Thompson's construction
Every operator becomes a small NFA with one way in and one way out, so the pieces can be plugged together:

```
 a        -->( )--a-->( )

 ab       -->( )--a-->( )--b-->( )

              +-ε->( )--a-->( )-ε-+
 a|b      -->( )                  +-->( )
              +-ε->( )--b-->( )-ε-+

               +--------ε---------+
               v                  |
 a*       -->( )--ε-->( )--a-->( )+
               |
               +--ε-->( )
```

Every character and operator adds a constant number of states, so the NFA is about as long as the pattern. (Counted repeats are the exception: `a{100}` is 100 copies.) In kleene, the NFA is stored as a list of instructions: a state is an index, and a state with two ε moves is a `split`.

## Two ways to run an NFA

### Try one path at a time: backtracking
At a `split`, take the first branch. If it fails, come back and take the other. PCRE, Perl, Python and `std::regex` work this way.

The cost is the number of *paths*. Take `(a?){3}a{3}` on `aaa`. The three `a?` can each take an `a` or not:

```
a? a? a?   letters left for a{3}   result
T  T  T    0                       fail
T  T  -    1                       fail
T  -  T    1                       fail
T  -  -    2                       fail
-  T  T    1                       fail
-  T  -    2                       fail
-  -  T    2                       fail
-  -  -    3                       match, on the last of 2^3 tries
```

With n in place of 3, there are 2^n tries. But look at the rows: many of them arrive at `a{3}` with the same number of letters left. They will fail in exactly the same way, and the backtracker finds that out again each time.

### Keep all states at once: lockstep
Read the text once. After every character, write down the *set* of states the NFA could be in.

What happens next depends only on the state and the rest of the text, never on how you got there. So a state needs to be in the set only once. With m states and n characters:

> at most m states × (n + 1) positions = **O(m × n)**

For a given pattern m is fixed, so the time is linear in the text. This is Thompson's algorithm from 1968. The **Pike VM** adds captures: every entry carries its own group positions, and the set is ordered by preference, so that the result is the one a backtracker would have found first.

The guarantee is about **one search**. Finding *all* matches needs another idea, which is the next section.

### All matches: know the future first
Finding all matches means one search per match, and each may read to the end of the text before it settles for something short. On `aaaa…`, the pattern `a.*b|a` finds n matches and reads up to n characters for each: *quadratic*, although every single search is linear. Most linear-time engines have this gap.

The searches read ahead to answer one question: *can a match still be reached from this state?* The answer depends only on the state and on the text that follows. So it can be computed once for all states and positions, from the end of the text to the beginning:

> a state is **live** at a position if it accepts the next character and the state behind it is live one position later

That is again at most m × n work. Afterwards, walk forwards with a *single* thread: at every choice, take the preferred branch if it is live. The walk never fails, so it never goes back, and all matches together cost O(m × n). (Frisch and Cardelli, 2004.)

There is a nice symmetry. Lockstep simulation reads forwards and keeps all states that the *past* allows. The backward pass keeps all states that the *future* allows. Where to go is known as soon as you have the second. [08-find-all.md](08-find-all.md) has a worked trace.

## Subset construction, and why it is lazy
A set of NFA states can itself be treated as *one state* of a DFA. That is the subset construction. Example: `a(b|c)*d`, anchored at the start, writing states as sets of the characters that can come next:

```
{a} --a--> {b,c,d} --b--> {b,c,d}      (back to the same set)
                   --c--> {b,c,d}
                   --d--> {match}
```

Three states, and one table lookup per character.

The catch: m NFA states have 2^m subsets. `[ab]*a[ab]{n}` asks whether the letter n + 1 places from the end is an `a`. A DFA must remember the last n + 1 letters, so it needs 2^(n+1) states.

Hence **lazy** construction: build a state only when the text leads to it. That is at most one per character, no matter how large the full DFA is. A cap on memory does the rest.

## Why backreferences don't fit
`(a*)b\1` matches the same number of a's on both sides of a `b`. To check that, a machine must remember how many a's it has seen, and that can be any number. A fixed number of states can't do it, so the language isn't regular.

In terms of the engine: the lockstep argument needs "same state, same position, same future". With `\1`, the future also depends on what group 1 captured. Two threads at the same pc can no longer be merged, and the bound is gone. Matching with backreferences is NP-hard in general, so no engine is known that supports them and is always fast.

That is why kleene rejects them with an error, as RE2 does.

## The Cloudflare pattern
The critical part of the rule was `.*(?:.*=.*)`, or `.*.*=.*`. This isn't an exponential pattern, only a polynomial one.

Take n letters `x` with no `=`. The first `.*` takes some of them, the second `.*` takes some of the rest, and then there is no `=`. The backtracker tries every pair of lengths:

- **Starting at position 0 only:** about n²/2 pairs. *Quadratic.*
- **Searching from every position:** about n²/2 for each of n starts. *Cubic.*

A lockstep engine keeps one set of states: "in the first `.*`", "in the second `.*`". Both survive every `x`, and the set never grows. *Linear.*

The measured curves are in the README. How the postmortem describes it, word for word, is in [refs/cloudflare.md](refs/cloudflare.md).

## Questions and answers
**Is "regular expression" the same as "regular language"?** In theory yes. In practice, engines with backreferences accept patterns that aren't regular.

**Which is faster, an NFA or a DFA?** Running a DFA is one lookup per character. Simulating an NFA costs up to m steps per character. But a DFA may have to be exponentially large, so it is built lazily.

**Is every backtracking engine exponential?** On bad patterns, yes, unless it remembers which (state, position) pairs have failed. With that memory it is O(m × n) too, but it needs m × n bits.
