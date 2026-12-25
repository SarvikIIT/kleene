#!/usr/bin/env python3
"""before_after.py: compares two builds of the same benchmark program.

Usage:  before_after.py NAME OLD_PROGRAM NEW_PROGRAM RUNS [ARGUMENTS...]
Writes: bench/results/NAME_before.csv and NAME_after.csv

A laptop that is in use gets faster and slower from one minute to the next. If all the old runs
came first, that would look like a difference between the builds. So the two take turns, and
each number is the median over all runs. The program has to print CSV, with text in the first
columns and numbers in the last ones. Pin it to a core with taskset, as run_all.sh does.
"""

import csv
import io
import pathlib
import statistics
import subprocess
import sys

BENCH = pathlib.Path(__file__).parent


def run(program, arguments):
    output = subprocess.run([program, *arguments], check=True, capture_output=True, text=True)
    return list(csv.reader(io.StringIO(output.stdout)))


def median_field(fields):
    try:
        return f"{statistics.median(map(float, fields)):.4g}"
    except ValueError:  # a name, or an empty field: the same in every run
        assert len(set(fields)) == 1, fields
        return fields[0]


def main():
    name, old, new, runs = sys.argv[1:5]
    tables = {old: [], new: []}
    for _ in range(int(runs)):
        for program in (old, new):
            tables[program].append(run(program, sys.argv[5:]))

    environment = subprocess.run([BENCH / "environment.sh"], check=True, capture_output=True, text=True)
    for program, suffix in ((old, "before"), (new, "after")):
        lines = [",".join(map(median_field, zip(*rows))) for rows in zip(*tables[program])]
        path = BENCH / "results" / f"{name}_{suffix}.csv"
        note = f"# median of {runs} runs, taking turns with the other build\n"
        path.write_text(environment.stdout + note + "\n".join(lines) + "\n")
        print(path)


if __name__ == "__main__":
    main()
