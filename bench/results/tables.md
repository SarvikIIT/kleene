# Benchmark tables

Written by `bench/plot.py` from the CSV files. Don't edit by hand.
Each cell is the median, with the slow end (p90 of the time) in brackets; 10 runs each.

## Does each line match? (MB/s)

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| literal | 191 (175) | 5,303 (5,095) | 2,097 (2,000) | 3,324 (3,231) | 4,137 (3,490) |
| ipv4 | 575 (570) | 3,852 (3,806) | 2,121 (2,073) | 1,804 (1,477) | 3,517 (3,360) |
| api_call | 61 (58) | 645 (606) | 910 (875) | 741 (652) | 2,149 (2,116) |
| ten_words | 27 (26) | 506 (475) | 832 (814) | 130 (123) | 819 (794) |
| ing_words | 81 (77) | 505 (491) | 790 (782) | 656 (631) | 2,675 (2,600) |
| status_5xx | 131 (127) | 1,425 (1,386) | 1,199 (1,154) | 543 (531) | 5,744 (5,204) |
| date | 436 (418) | 1,889 (1,795) | 1,670 (1,633) | 523 (499) | 5,535 (5,254) |

## Count all matches in the file (MB/s)

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| literal | 150 (144) | 1,185 (1,156) | 2,134 (1,973) | 3,556 (3,514) | 6,579 (6,285) |
| ipv4 | 67 (64) | 141 (138) | 478 (473) | 154 (126) | 981 (938) |
| api_call | 45 (43) | 206 (190) | 686 (659) | 709 (684) | 2,107 (2,085) |
| ten_words | 24 (22) | 215 (204) | 764 (747) | 101 (86) | 775 (743) |
| ing_words | 70 (67) | 296 (280) | 639 (612) | 112 (107) | 1,513 (1,324) |
| status_5xx | 128 (123) | 1,584 (1,524) | 2,028 (1,971) | 602 (581) | 16,260 (15,466) |
| date | 100 (97) | 190 (178) | 527 (506) | 155 (147) | 2,669 (2,615) |

## Compiling the pattern (microseconds)

| pattern | std::regex | kleene | re2 | pcre2 | pcre2-jit |
|---|---:|---:|---:|---:|---:|
| literal | 0.3 (0.3) | 1.1 (1.1) | 1.2 (1.2) | 0.2 (0.2) | 2.8 (2.9) |
| ipv4 | 2.9 (3.0) | 1.4 (1.4) | 2.5 (2.6) | 0.4 (0.4) | 3.8 (4.1) |
| api_call | 2.1 (2.4) | 3.0 (3.5) | 5.4 (5.6) | 0.8 (0.9) | 6.0 (6.2) |
| ten_words | 2.6 (3.0) | 4.8 (4.9) | 7.3 (7.7) | 1.8 (1.9) | 7.5 (7.7) |
| ing_words | 0.9 (0.9) | 1.0 (1.1) | 1.3 (1.3) | 0.3 (0.3) | 2.8 (2.9) |
| status_5xx | 1.5 (1.6) | 1.0 (1.0) | 1.3 (1.4) | 0.2 (0.2) | 2.9 (3.0) |
| date | 3.1 (3.2) | 1.6 (1.7) | 3.1 (3.2) | 0.3 (0.3) | 3.2 (3.3) |

## Growth with the length of the text

| input | engine | slope | largest n finished | its time | then |
|---|---|---:|---:|---:|---|
| cloudflare_core | std::regex | 2.01 | 10,000 | 1,379 ms | crash |
| cloudflare_core | pcre2 |  | 1,000 | 3.357 ms | limit-hit |
| cloudflare_core | pcre2-raised | 2.00 | 10,000 | 331.6 ms | timeout |
| cloudflare_core | pcre2-jit | 1.99 | 100,000 | 1,570 ms | - |
| cloudflare_core | pcre2-jit-raised | 1.99 | 100,000 | 1,576 ms | - |
| cloudflare_core | re2 | 0.01 | 100,000 | 0.000676 ms | - |
| cloudflare_core | kleene | 0.01 | 100,000 | 0.000384 ms | - |
| cloudflare_core | kleene-pike | 1.00 | 100,000 | 8.662 ms | - |
| cloudflare_core | kleene-backtrack | 1.99 | 10,000 | 623.4 ms | timeout |
| cloudflare_full | std::regex | | | | cannot-compile |
| cloudflare_full | pcre2 |  | 1,000 | 3.346 ms | limit-hit |
| cloudflare_full | pcre2-raised | 2.00 | 10,000 | 358.7 ms | timeout |
| cloudflare_full | pcre2-jit | 1.99 | 100,000 | 1,570 ms | - |
| cloudflare_full | pcre2-jit-raised | 1.99 | 100,000 | 1,576 ms | - |
| cloudflare_full | re2 | -0.01 | 100,000 | 0.001288 ms | - |
| cloudflare_full | kleene | -0.01 | 100,000 | 0.001642 ms | - |
| cloudflare_full | kleene-pike | 0.99 | 100,000 | 10.15 ms | - |
| cloudflare_full | kleene-backtrack | 2.00 | 10,000 | 674.3 ms | timeout |
| cloudflare_nomatch | std::regex |  | 1,000 | 4,442 ms | timeout; crash |
| cloudflare_nomatch | pcre2 | 0.63 | 100,000 | 0.000876 ms | - |
| cloudflare_nomatch | pcre2-raised | 0.62 | 100,000 | 0.000867 ms | - |
| cloudflare_nomatch | pcre2-jit | 0.39 | 100,000 | 0.002833 ms | - |
| cloudflare_nomatch | pcre2-jit-raised | 0.41 | 100,000 | 0.00293 ms | - |
| cloudflare_nomatch | re2 | 0.91 | 100,000 | 0.1051 ms | - |
| cloudflare_nomatch | kleene | 0.96 | 100,000 | 0.1744 ms | - |
| cloudflare_nomatch | kleene-pike | 1.01 | 100,000 | 6.685 ms | - |
| cloudflare_nomatch | kleene-backtrack |  | 1,000 | 2,146 ms | timeout |
| count_all | std::regex | 2.00 | 10,000 | 1,409 ms | crash |
| count_all | pcre2 | 1.96 | 10,000 | 354.8 ms | timeout |
| count_all | pcre2-raised | 1.96 | 10,000 | 360.7 ms | timeout |
| count_all | pcre2-jit | 1.96 | 100,000 | 1,633 ms | timeout |
| count_all | pcre2-jit-raised | 1.96 | 100,000 | 1,651 ms | timeout |
| count_all | re2 | 1.92 | 10,000 | 65.95 ms | timeout |
| count_all | kleene | 1.00 | 10,000,000 | 2,030 ms | - |

## (a?){n}a{n} on n letters a

| engine | largest n finished | its time | then |
|---|---:|---:|---|
| std::regex | 25 | 2,498 ms | timeout at n = 26 |
| pcre2 | 22 | 140.1 ms | limit-hit at n = 23 |
| pcre2-raised | 27 | 4,937 ms | timeout at n = 28 |
| pcre2-jit | 21 | 5.894 ms | limit-hit at n = 22 |
| pcre2-jit-raised | 30 | 3,035 ms | - |
| re2 | 30 | 0.04913 ms | - |
| kleene | 30 | 0.02988 ms | - |
| kleene-pike | 30 | 0.03702 ms | - |
| kleene-backtrack | 26 | 2,841 ms | timeout at n = 27 |
