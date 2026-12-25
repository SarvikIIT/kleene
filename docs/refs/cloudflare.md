# Notes: Cloudflare outage, 2 July 2019

Source: "Details of the Cloudflare outage on July 2, 2019", John Graham-Cumming.
<https://blog.cloudflare.com/details-of-the-cloudflare-outage-on-july-2-2019/> (fetched 2026-12-25)

Everything in a quote block is verbatim from the post.

## Impact
> the real story of how the Cloudflare service went down for 27 minutes is much more complex than “a regular expression went bad”

> The following graph shows CPUs dedicated to serving HTTP/HTTPS traffic spiking to nearly 100% usage across the servers in our network.

> This resulted in our customers (and their customers) seeing a 502 error page when visiting any Cloudflare domain.

> a leader in our Solutions Engineering group told me we had lost 80% of our traffic

The post gives the traffic loss as 80%.

## Cause
> The Lua WAF uses PCRE internally, and it uses backtracking for matching and has no mechanism to protect against a runaway expression.

> The regular expression engine being used didn’t have complexity guarantees.

> Switching to either the re2 or Rust regex engine which both have run-time guarantees. (ETA: July 31)

## The full regex
```
(?:(?:\"|'|\]|\}|\\|\d|(?:nan|infinity|true|false|null|undefined|symbol|math)|\`|\-|\+)+[)]*;?((?:\s|-|~|!|{}|\|\||\+)*.*(?:.*=.*)))
```
> The critical part is .*(?:.*=.*).

> we can safely ignore it and treat the pattern as .*.*=.*

It needs no flags, `\b` or lookaround, so kleene can benchmark it unaltered.

## Step counts (Perl Regexp::Debugger steps, not kleene VM instructions)
| Pattern | Input | Steps |
|---|---|---|
| `.*.*=.*` | `x=x` | 23 |
| `.*.*=.*` | `x=xx` | 33 |
| `.*.*=.*` | `x=xxx` | 45 |
| `.*.*=.*` | `x=` + 20 `x` | 555 |
| `.*.*=.*` | 20 `x`, no `=` (no match) | 4,067 |
| `.*.*=.*;` | `x=x` | 90 |
| `.*.*=.*;` | `x=` + 20 `x` | 5,353 |

> That’s bad because as the input size goes up the match time goes up super-linearly.
