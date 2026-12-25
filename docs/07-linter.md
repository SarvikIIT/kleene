# 07: The ReDoS linter

Code: `src/lint.cpp`, `tools/klint.cpp`. Tests: `tests/lint_test.cpp`. Try it: `./build/release/klint '(a+)+b'`.

## Its job
kleene can't be attacked with a slow pattern, but most software uses a backtracking engine: PCRE, `std::regex`, Python, JavaScript. The linter warns people about patterns that are dangerous *there*. It attacks the pattern, measures the damage with kleene's own backtracker, and shows the evidence.

## The method
1. **Parse.** Unsupported syntax gives `UNSUPPORTED`, with the reason.
2. **Baseline.** Run one short text that fits the pattern. More than a million steps means that the pattern is expensive whatever the text, like `(a?){20}a{20}`.
3. **Build attacks.** For every unbounded repeat: `prefix + pump × k + suffix`.
   - *prefix*: a short text that gets from the start of the pattern to the repeat
   - *pump*: a text that takes the loop round once
   - *suffix*: something that is likely to make the match fail, since backtracking only happens on failure
4. **Measure** the steps for k = 4, 8, 16, 32, 64, up to a limit of 10^8.
5. **Classify** the growth, and report the worst attack.

### Choosing the bytes
For `.*.*=.*`, any byte will do as a pump as far as `.*` is concerned, but they behave very differently. So the linter groups all 256 bytes into **kinds**: two bytes are of the same kind if the same literals and classes of the pattern accept them. Here there are three: `=`, newline, and everything else. One byte of each kind is tried, so nothing is missed by an unlucky choice.

### Telling polynomial from exponential
Let r = steps(2k) / steps(k).
- **Polynomial** of degree d: r tends to 2^d, a constant. So log r stays the same.
- **Exponential**: steps(2k) ≈ steps(k)², so r is squared every time. So **log r doubles**.

The linter looks at log r(next) / log r. Above 1.6 throughout means exponential. A limit on r itself wouldn't work: a cubic pattern has r = 8, more than some exponential ones have for small k.

| Verdict | Meaning |
|---|---|
| `LINEAR` | log2 r ≤ 1.3 at the end. No attack was found. |
| `POLYNOMIAL (degree ~d)` | d is the last log2 r. Degree 2 and up can already be an outage. |
| `EXPONENTIAL` | A few dozen characters are enough to hang a process. |
| `SEVERE` | The step limit came so early that the kind of growth is unclear. |
| `UNSUPPORTED` | The pattern uses syntax that kleene doesn't accept. |

## Worked example: `(a+)+b`
```
attack:   "" + "a" * k + "x"
cause:    nested repeats: '(a+)+' at offset 0 contains 'a+' at offset 1, ...

     k   steps (whole text)
     4                  108
     8                 1788
    16               458748
    32          > 100000000
```
Ratios: 1788 / 108 ≈ 16.6 and 458748 / 1788 ≈ 256.6. Their logs (base 2) are 4.05 and 8.00: doubled. So it is exponential, although the third doubling couldn't even be measured. A run of n a's can be cut into pieces in 2^(n-1) ways, and after the `x` breaks the match, all of them are tried.

## A surprise: Cloudflare's pattern can be attacked harder than it was
The postmortem analyses `.*.*=.*` on a run of `x`: two loops compete, and the cost is quadratic. klint finds something worse: a run of `=` followed by a newline. Now the literal `=` can match at any position too, so all *three* loops compete, and the growth is **cubic** (degree ~2.9). For the full rule klint reports degree ~3.8, with a run of `+`.

## The second column
"Search anywhere" is what a naive engine pays if the match may start at any position. It adds up to one degree for almost any pattern, as `[a-z]+@[a-z]+\.com` shows: 194 steps for the whole text at k = 64, but 6,372 for the search. Real engines soften this with tricks, such as checking first whether an `@` occurs at all. If it counted, nearly every pattern would be flagged, so it is only shown.

## When it is wrong
- **False negatives.** Only one loop is pumped at a time, and always with the same text. An attack that needs two different pumped parts, or a clever prefix, is missed.
- **False positives.** Real engines have optimizations that kleene's backtracker lacks, so a flagged pattern may be harmless in one particular engine.
- **Repeats with a maximum below 64** aren't pumped. Only the baseline can catch them.
- **The hint is a guess.** It names two repeats that accept the pumped byte. It doesn't prove that they interact.
- **Unsupported syntax.** Patterns with lookaround or backreferences aren't analysed at all.

As a sanity check, 20 patterns were also timed in Python's `re`, using klint's attack strings. All verdicts agreed.

## On a real rule set
`tools/lint_rules.py` runs klint over every regex in the OWASP Core Rule Set, the rules used by ModSecurity and other web application firewalls. Version 4.32.0, counts in [crs_summary.csv](../bench/results/crs_summary.csv):

| Verdict | Regexes |
|---|---:|
| `LINEAR` | 286 |
| `POLYNOMIAL` | 36 |
| `SEVERE` | 3 |
| `UNSUPPORTED` | 14 |
| total | 339 |

All 14 unsupported ones are down to small gaps in the syntax: `\x{...}` (9), flags other than `i` (3), `\A` and `\z` (1 each). None needs backreferences or lookaround.

**How good are the 39 warnings?** With `--pcre2-check` the script runs each attack text in PCRE2, at about 1000, 2000 and 4000 bytes, and measures the CPU time:

| In PCRE2 | Regexes |
|---|---:|
| confirmed: grows at least like n^1.5 | 21 |
| confirmed: hits a limit of 300 million backtracking steps | 3 |
| not confirmed | 15 |

The line at n^1.5 isn't delicate. In four runs, all 21 grew at least like n^1.79 and the 15 others at most like n^0.94, and every regex got the same result each time. klint judges by matching the *whole* text, while PCRE2 searches. So for those 15, PCRE2 may find a match inside the attack text, or notice at once that a required character is missing.

To repeat it:
```
curl -LO https://github.com/coreruleset/coreruleset/releases/download/v4.32.0/coreruleset-4.32.0-minimal.tar.gz
echo "becbc0aee4c02ef34916127292805b6cc0fcb3f6335dbf1cfa82dbf8e0576f9c  coreruleset-4.32.0-minimal.tar.gz" | sha256sum -c
mkdir crs && tar xzf coreruleset-4.32.0-minimal.tar.gz -C crs
python3 tools/lint_rules.py crs --pcre2-check --out crs.private.csv --summary crs_summary.csv
```

**A flagged rule is not a vulnerability.** Most of the 24 take less than 20 ms on 4000 bytes. Firewalls limit the size of what they match and the number of backtracking steps. That is why this page lists no rule numbers or attack texts: anything that looks serious belongs with the maintainers first ([their policy](https://github.com/coreruleset/coreruleset/security/policy)).

## Complexity
(number of repeats) × (kinds of bytes) × (5 suffixes) attacks. Each is first measured with a limit of 10^6 steps. Only the worst one gets the full 10^8.

## Questions and answers
**Why not analyse the NFA statically?** That is the thorough solution: look for a state that can loop back to itself in two ways on the same text. Measuring is much simpler, and its evidence is easy to check.

**How do you avoid flagging everything?** By matching the whole text instead of searching, so that restarting at each position doesn't count.

**Why does the suffix matter?** Without a failure there is no backtracking. `(a+)+b` is instant on `aaaab`.

**What would you improve?** Attacks with two pumped parts, and a static check that explains *why* a pattern is ambiguous.
