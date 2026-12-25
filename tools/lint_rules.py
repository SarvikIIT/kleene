"""lint_rules.py: runs klint over every regex in a ModSecurity rule set.

Usage: python3 tools/lint_rules.py RULES_DIR --out NAME.private.csv --summary SUMMARY.csv
                                   [--pcre2-check] [--klint PATH]

Made for the OWASP Core Rule Set (https://github.com/coreruleset/coreruleset). It reads the
*.conf files and takes the argument of each "@rx" operator.

--out gets one line per regex, with rule number and attack text. Git ignores *.private.csv: such
findings belong with the maintainers of the rules first. --summary gets only the counts.

--pcre2-check runs the attack texts of all flagged regexes in PCRE2, the library that these rules
are written for, to see which warnings hold there. A warning is CONFIRMED if, in a search,
  - PCRE2 runs into a limit of 300 million backtracking steps (30 times its default), or
  - its CPU time grows at least like n^1.5 from about 1000 to 4000 bytes (1 would be linear, 2
    quadratic) and reaches 0.1 ms. Below that, growth can't be told from noise.
"""
import argparse
import collections
import concurrent.futures
import csv
import ctypes
import ctypes.util
import math
import os
import re
import subprocess
import time
from pathlib import Path

RX = re.compile(r'"!?@rx ((?:[^"\\]|\\.)*)"')


def rules(directory):
    """Yields (rule id, regex) for each @rx operator."""
    for path in sorted(Path(directory).rglob("*.conf")):
        text = re.sub(r"\\\n\s*", " ", path.read_text(encoding="utf-8"))  # join continued lines
        for line in text.splitlines():
            if line.lstrip().startswith("#"):
                continue
            rule_id = re.search(r"\bid:(\d+)", line)
            for match in RX.finditer(line):
                # Inside the configuration file's quotes, \" stands for a plain quote.
                yield rule_id[1] if rule_id else "chained", match[1].replace('\\"', '"')


def lint(klint, regex):
    """Returns (verdict, degree, detail), taken from klint's output."""
    try:
        output = subprocess.run([klint, regex], capture_output=True, text=True, timeout=60,
                                errors="replace").stdout
    except subprocess.TimeoutExpired:
        return "TIMEOUT", "", ""
    fields = dict(re.findall(r"^(\w+): +(.*)$", output, re.MULTILINE))
    verdict = fields["verdict"].split()[0]
    if verdict == "LINEAR" and "warning" in fields:
        verdict = "LINEAR but expensive"
    degree = re.search(r"degree ~([\d.]+)", fields["verdict"])
    return verdict, degree[1] if degree else "", fields.get("reason", fields.get("attack", ""))


# ---- The check with PCRE2 ----

DOTALL, DOLLAR_ENDONLY = 0x20, 0x10  # the options that ModSecurity compiles its patterns with
MATCH_LIMIT = 300_000_000
ERROR_NOMATCH, ERROR_MATCHLIMIT = -1, -47
SIZES = (1000, 2000, 4000)  # bytes
MIN_GROWTH, MIN_MS = 1.5, 0.1


def attack_text(attack, size):
    """Builds the text from klint's description, "prefix" + "pump" * k + "suffix"."""
    def unescape(match):
        code = match[1]
        return "\n" if code == "n" else chr(int(code[1:], 16)) if code[0] == "x" else code

    parts = re.fullmatch(r'"(.*)" \+ "(.*)" \* k \+ "(.*)"', attack).groups()
    prefix, pump, suffix = (re.sub(r"\\(x[0-9a-f]{2}|.)", unescape, part) for part in parts)
    return (prefix + pump * max(1, size // len(pump)) + suffix).encode("latin-1")


class Pcre2:
    """Just enough of the C library, through ctypes."""

    def __init__(self):
        self.lib = ctypes.CDLL(ctypes.util.find_library("pcre2-8"))
        pointer, size = ctypes.c_void_p, ctypes.c_size_t
        for name, result, arguments in [
            ("compile", pointer, [ctypes.c_char_p, size, ctypes.c_uint32,
                                  ctypes.POINTER(ctypes.c_int), ctypes.POINTER(size), pointer]),
            ("match_context_create", pointer, [pointer]),
            ("set_match_limit", ctypes.c_int, [pointer, ctypes.c_uint32]),
            ("match_data_create_from_pattern", pointer, [pointer, pointer]),
            ("match", ctypes.c_int, [pointer, ctypes.c_char_p, size, size, ctypes.c_uint32,
                                     pointer, pointer]),
        ]:
            function = getattr(self.lib, f"pcre2_{name}_8")
            function.restype, function.argtypes = result, arguments

    def check(self, regex, attack):
        """Returns (CONFIRMED or not, the reason with the measured times)."""
        pattern = regex.encode("utf-8")
        code = self.lib.pcre2_compile_8(pattern, len(pattern), DOTALL | DOLLAR_ENDONLY,
                                        ctypes.c_int(), ctypes.c_size_t(), None)
        if not code:
            return "DOES NOT COMPILE", ""
        context = self.lib.pcre2_match_context_create_8(None)
        self.lib.pcre2_set_match_limit_8(context, MATCH_LIMIT)
        data = self.lib.pcre2_match_data_create_from_pattern_8(code, None)

        # CPU time, so that waiting for other programs doesn't count. The sizes take turns, so
        # that a slow phase of the machine hits all of them, and the best of 7 rounds counts.
        texts = [attack_text(attack, size) for size in SIZES]
        best = [math.inf] * len(SIZES)
        for _ in range(7):
            for i, text in enumerate(texts):
                start = time.thread_time()
                result = self.lib.pcre2_match_8(code, text, len(text), 0, 0, data, context)
                best[i] = min(best[i], 1000 * (time.thread_time() - start))
                if result == ERROR_MATCHLIMIT:
                    return "CONFIRMED (limit)", f"gave up at {len(text)} bytes"
                if result < ERROR_NOMATCH:
                    return "ERROR", str(result)
        growth = math.log(best[-1] / best[0]) / math.log(SIZES[-1] / SIZES[0])
        confirmed = growth >= MIN_GROWTH and best[-1] >= MIN_MS
        return ("CONFIRMED (growth)" if confirmed else "NOT CONFIRMED",
                f"n^{growth:.2f}: " + " / ".join(f"{t:.4g}" for t in best) + " ms")


# ---- Main ----


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("rules_dir")
    parser.add_argument("--out", required=True)
    parser.add_argument("--summary", required=True)
    parser.add_argument("--pcre2-check", action="store_true")
    parser.add_argument("--klint", default="build/release/klint")
    options = parser.parse_args()
    if not options.out.endswith(".private.csv"):
        parser.error("--out must end in .private.csv, so that git ignores it")

    found = list(rules(options.rules_dir))
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) // 2)) as pool:
        verdicts = list(pool.map(lambda rule: lint(options.klint, rule[1]), found))

    checks = [("", "")] * len(found)
    if options.pcre2_check:
        pcre2 = Pcre2()
        flagged = [i for i, v in enumerate(verdicts) if v[0] not in ("LINEAR", "UNSUPPORTED")]
        with concurrent.futures.ThreadPoolExecutor(4) as pool:  # few, to keep the times steady
            results = pool.map(lambda i: pcre2.check(found[i][1], verdicts[i][2]), flagged)
            for i, result in zip(flagged, results):
                checks[i] = result

    with open(options.out, "w", encoding="utf-8", newline="") as file:
        out = csv.writer(file, lineterminator="\n")
        out.writerow(["rule", "verdict", "degree", "detail", "pcre2", "pcre2 times", "regex"])
        for (rule_id, regex), verdict, check in zip(found, verdicts, checks):
            out.writerow([rule_id, *verdict, *check, regex])

    summary = [("total", len(found))]
    summary += collections.Counter(v[0] for v in verdicts).most_common()
    summary += collections.Counter("unsupported: " + re.sub(r" \(offset \d+\)", "", v[2])
                                   for v in verdicts if v[0] == "UNSUPPORTED").most_common()
    summary += collections.Counter("flagged, PCRE2 check: " + c[0]
                                   for c in checks if c[0]).most_common()
    with open(options.summary, "w", encoding="utf-8", newline="") as file:
        out = csv.writer(file, lineterminator="\n")
        out.writerows([("result", "regexes"), *summary])
    for name, count in summary:
        print(f"{count:5}  {name}")


if __name__ == "__main__":
    main()
