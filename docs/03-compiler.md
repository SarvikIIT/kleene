# 03: The compiler

Code: `src/compiler.cpp`, `src/program.h`. Tests: `tests/compiler_test.cpp`. Try it: `./build/debug/kdump 'a(b|c)*d'`.
Read first: Cox, [regexp2](https://swtch.com/~rsc/regexp/regexp2.html), up to "Compiling Regular Expressions to VM code".

## Its job
The compiler turns the AST into a **Program**: a flat list of small instructions. The program is an NFA written as code. Each instruction is a state, its index (the **pc**) is the state's name, and "go to" is an edge. The backtracker, the Pike VM and the lazy DFA all run this same program.

## The instructions
| Instruction | Consumes a byte? | Then |
|---|---|---|
| `byte 'a'` | yes, if it equals `a` | pc + 1 |
| `class [a-z]` | yes, if it is in the set | pc + 1 |
| `split x, y` | no | **both** x and y; x is preferred |
| `jmp x` | no | x |
| `save n` | no | stores the position in slot n, then pc + 1 |
| `assert_begin`, `assert_end` | no | pc + 1 if the position is the start (end) of the text |
| `word_boundary`, `not_word_boundary` | no | pc + 1 if the position is (is not) between a word byte and something else |
| `match` | no | done |

`split` is where the nondeterminism lives. A backtracker reads it as "try x, and if that fails, try y". The Pike VM reads it as "do both at once". That difference is the whole project.

## The rules (Thompson's construction)
Each AST node becomes a **fragment**: code entered at the top and left by falling off the bottom. Because every fragment has that shape, they can simply be placed one after another.

```
ab           a                    a|b          split L1, L2
             b                            L1:  a
                                               jmp L3
                                          L2:  b
                                          L3:

a*     L1:   split L2, L3         a+      L1:  a
       L2:   a                                 split L1, L3
             jmp L1                       L3:
       L3:

a?           split L1, L2         (a)          save 2k
       L1:   a                                 a
       L2:                                     save 2k+1

a{3}         a                    whole        save 0
             a                    pattern      <pattern>
             a                                 save 1
                                               match
```

**Greedy or lazy is only the order of the split's targets.** `a*` is `split body, exit`. `a*?` is `split exit, body`. No engine needs to know the word "lazy".

### Counted repeats: copies, and nested optionals
`a{2,4}` is two required copies, then two optional ones: `aa(a(a)?)?`, not `aaa?a?`.

With `a?a?`, a single `a` could be matched by the first copy or by the second: two paths for one result. With n copies there are exponentially many such paths, and a backtracker tries them all on failure. Nested, the second copy is reachable only through the first, so there is one path per length. In code, nesting just means that every split exits to the same place:

```
a{1,3}    1: a
          2: split 3, 6
          3: a
          4: split 5, 6     <- also exits to 6, not to "the next optional"
          5: a
          6:
```

### `a{2,}` is `a a+`
Not `a a a*`. The two are the same unless the body can match empty. Then `a*` could begin one more, empty, iteration after the required ones, and overwrite their captures. The random test against RE2 found this; no hand-written test had.

### A star over something that can match empty
Take `(?:a?)*`. With the plain rule, the loop is:

```
1: split 2, 5
2: split 3, 4       the a?
3: a
4: jmp 1
5:
```
Suppose the body matches empty: 1 → 2 → 4 → 1. We are back at pc 1 at the same position. An engine that refuses to visit a pc twice at one position **drops the thread here**, although the right move is to leave the loop. The lost thread had a certain priority, so a lower-priority one wins, and the reported match is wrong.

The fix is to compile `e*` as `(e+)?` when `e` is nullable:

```
1: split 2, 5
2: split 3, 4
3: a
4: split 2, 5       a different instruction from 1, so it hasn't been visited yet and can exit
5:
```
Concrete case: `(?:c??)*` on `ccbccc`. The lazy `c??` prefers empty, so the right answer is the empty match at 0. The plain rule gives `[0,2)`. RE2 uses the same fix.

## Worked example: `a(b|c)*d`
AST: `cat('a' *(group1(alt('b' 'c'))) 'd')`

```
 0: save 0         start of the whole match (group 0)
 1: byte 'a'       the literal a
 2: split 3, 10    the star: enter the body (preferred, since it's greedy) or leave
 3: save 2         start of group 1
 4: split 5, 7     the alternation: b (preferred) or c
 5: byte 'b'
 6: jmp 8          skip the right branch
 7: byte 'c'
 8: save 3         end of group 1
 9: jmp 2          back to the star's split
10: byte 'd'       the literal d
11: save 1         end of the whole match
12: match
```
If the group runs several times, slots 2 and 3 are overwritten each time. That is why a repeated group reports its **last** iteration.

## `anchored_begin`
If every match must start at position 0, a search needn't try other positions. That has to be computed over the whole tree. Checking only the first node would call `^a|b` anchored, and `search("xb")` would miss the `b`. An alternation is anchored only if *all* branches are, and a repeat only if it runs at least once.

## Complexity
- **Time and size:** O(m), where m is the pattern length after expanding counted repeats.
- **Limits:** at most 100,000 instructions, checked on every emit so that a huge pattern fails before it uses the memory. This keeps |program| bounded in the engines' O(|program| × |text|) guarantee.

## Edge cases
- `(a){2}` copies the group, and both copies write the *same* slots.
- `a{0}` and `()` emit no code for the body at all.
- `(?:)*` compiles to two splits that chase each other. It is up to the engines not to loop on it.

## Questions and answers
**Why compile to instructions rather than build a graph of nodes?** The instructions are the graph. An array is compact, a state is just an integer, and "have I visited this state?" becomes an array lookup.

**How big is the program?** Linear in the pattern, except counted repeats, which are copies. Those are capped at 1000, and so are products of nested counts.

**Where does priority come from?** From the order of the two targets in `split`. The compiler decides it; the engines only have to respect it.

**Why the special case for nullable stars?** The "visit each pc once per position" rule would drop a thread that should leave the loop. Two distinct splits avoid that.

**Why nested optionals?** One path per length instead of exponentially many. It matters to a backtracker, and it keeps the thread lists short.
