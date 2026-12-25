"""plot.py: turns the raw CSV files in bench/results/ into plots and tables.

Usage: python3 bench/plot.py

Reads:   normal.csv (Google Benchmark), pathological.csv and count_all_after.csv (run_isolated.sh)
Writes:  exponential.png, cloudflare.png, count_all.png, throughput.png, and tables.md with the median and p90
         of every measurement and the fitted growth rates. The README quotes tables.md.
"""
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

RESULTS = Path(__file__).parent / "results"
COLOURS = {
    "std::regex": "#7f7f7f", "pcre2": "#d62728", "pcre2-raised": "#ff7f0e", "pcre2-jit": "#9467bd",
    "pcre2-jit-raised": "#e377c2", "re2": "#1f77b4", "kleene": "#2ca02c", "kleene-pike": "#98df8a",
    "kleene-backtrack": "#8c564b",
}
NORMAL_ENGINES = ["std::regex", "kleene", "re2", "pcre2", "pcre2-jit"]
FAILURES = {"timeout": "x", "limit-hit": "v", "crash": "*"}  # outcome -> marker
CLOUDFLARE = {
    "cloudflare_core": '.*(?:.*=.*)   on "x=xxx..."',
    "cloudflare_full": 'the full rule   on "\\"x=xxx..."',
    "cloudflare_nomatch": '.*(?:.*=.*)   on "xxx..." (no match)',
}


def draw_growth(axis, rows, ylabel="time for one search (s)"):
    """One line per engine. A failure is a marker where the line ends, never an invented time."""
    for engine, colour in COLOURS.items():
        mine = rows[rows.engine == engine]
        ok = mine[mine.outcome == "ok"]
        if ok.empty:
            continue
        axis.plot(ok.n, ok.ns / 1e9, ".-", color=colour, label=engine, linewidth=1.4)
        for outcome, marker in FAILURES.items():
            failed = mine[mine.outcome == outcome]
            height = 5 if outcome == "timeout" else ok.ns.iloc[-1] / 1e9
            axis.plot(failed.n, [height] * len(failed), marker, color=colour, markersize=8,
                      linestyle="none")
    axis.axhline(5, color="black", linewidth=0.8, linestyle=":")
    axis.text(0.01, 5.6, "stopped after 5 s", fontsize=8, transform=axis.get_yaxis_transform())
    axis.set_yscale("log")
    axis.set_ylabel(ylabel)
    axis.grid(alpha=0.3)


def add_legend(figure, axis):
    for outcome, marker in FAILURES.items():
        axis.plot([], [], marker, color="black", linestyle="none", label=outcome)
    handles, labels = axis.get_legend_handles_labels()
    figure.legend(handles, labels, loc="outside lower center", ncols=6, fontsize=9)


def plot_exponential(data):
    figure, axis = plt.subplots(figsize=(10, 6), layout="constrained")
    draw_growth(axis, data[data.workload == "exponential"])
    axis.set_xlabel("n")
    axis.set_title("(a?){n}a{n} on n letters a: exponential for backtrackers")
    add_legend(figure, axis)
    figure.savefig(RESULTS / "exponential.png", dpi=130)


def plot_cloudflare(data):
    figure, axes = plt.subplots(1, 3, figsize=(14, 5.5), sharey=True, layout="constrained")
    for axis, (workload, title) in zip(axes, CLOUDFLARE.items()):
        draw_growth(axis, data[data.workload == workload])
        axis.set_xscale("log")
        axis.set_xlabel("number of x")
        axis.set_title(title, fontsize=11)
    add_legend(figure, axes[0])
    figure.savefig(RESULTS / "cloudflare.png", dpi=130)


def plot_count_all(data):
    figure, axis = plt.subplots(figsize=(10, 6), layout="constrained")
    draw_growth(axis, data[data.workload == "count_all"], "time to count all matches (s)")
    axis.set_xscale("log")
    axis.set_xlabel("n")
    axis.set_title("Count all matches of a.*b|a in n letters a")
    add_legend(figure, axis)
    figure.savefig(RESULTS / "count_all.png", dpi=130)


def load_normal():
    """One row per repetition, with the parts of the benchmark's name as columns."""
    raw = pd.read_csv(RESULTS / "normal.csv", comment="#")
    raw = raw[raw.name.str.endswith("repeats:10")]  # drop Google Benchmark's own aggregates
    parts = raw.name.str.split("/", expand=True)
    return raw.assign(mode=parts[0], workload=parts[1], engine=parts[2])


def summarise(rows, value):
    """Median and p90 of the time, as a workload x engine table. p90 = the slow end."""
    groups = rows.groupby(["workload", "engine"], sort=False).real_time
    median, p90 = (g.unstack()[NORMAL_ENGINES] for g in (groups.median(), groups.quantile(0.9)))
    return value(median), value(p90)


def plot_throughput(tables):
    figure, axes = plt.subplots(2, 1, figsize=(11, 8), layout="constrained")
    titles = {"lines": "Does each line match?", "count": "Count all matches in the whole file"}
    for axis, (mode, title) in zip(axes, titles.items()):
        median = tables[mode][0]
        median.plot.bar(ax=axis, color=[COLOURS[e] for e in median.columns], width=0.8, rot=0,
                        legend=False)
        axis.set_yscale("log")
        axis.set_ylabel("MB/s (log scale)")
        axis.set_xlabel("")
        axis.set_title(title)
        axis.grid(axis="y", alpha=0.3)
    figure.legend(*axes[0].get_legend_handles_labels(), loc="outside lower center", ncols=5)
    figure.savefig(RESULTS / "throughput.png", dpi=130)


def markdown(median, p90, digits):
    lines = ["| pattern | " + " | ".join(median.columns) + " |",
             "|---|" + "---:|" * len(median.columns)]
    for workload in median.index:
        cells = [f"{median.at[workload, e]:,.{digits}f} ({p90.at[workload, e]:,.{digits}f})"
                 for e in median.columns]
        lines.append(f"| {workload} | " + " | ".join(cells) + " |")
    return "\n".join(lines)


def growth_table(data):
    """The slope of log(time) against log(n), from n = 1000 up: 1 is linear, 2 is quadratic."""
    lines = ["| input | engine | slope | largest n finished | its time | then |",
             "|---|---|---:|---:|---:|---|"]
    for workload in [*CLOUDFLARE, "count_all"]:
        for engine in COLOURS:
            mine = data[(data.workload == workload) & (data.engine == engine)]
            if mine.empty:
                continue
            ok = mine[mine.outcome == "ok"]
            failed = mine[mine.outcome != "ok"]
            then = "; ".join(failed.outcome.unique()) or "-"
            if ok.empty:
                lines.append(f"| {workload} | {engine} | | | | {then} |")
                continue
            tail = ok[ok.n >= 1000]
            slope = f"{np.polyfit(np.log(tail.n), np.log(tail.ns), 1)[0]:.2f}" if len(tail) > 1 else ""
            last = ok.iloc[-1]
            lines.append(f"| {workload} | {engine} | {slope} | {last.n:,} | "
                         f"{last.ns / 1e6:,.4g} ms | {then} |")
    return "\n".join(lines)


def exponential_table(data):
    lines = ["| engine | largest n finished | its time | then |", "|---|---:|---:|---|"]
    for engine in COLOURS:
        mine = data[(data.workload == "exponential") & (data.engine == engine)]
        ok, failed = mine[mine.outcome == "ok"], mine[mine.outcome != "ok"]
        then = "-" if failed.empty else f"{failed.outcome.iloc[0]} at n = {failed.n.iloc[0]}"
        lines.append(f"| {engine} | {ok.n.max()} | {ok.ns.iloc[-1] / 1e6:,.4g} ms | {then} |")
    return "\n".join(lines)


def main():
    hard = pd.concat([pd.read_csv(RESULTS / name, comment="#")
                      for name in ("pathological.csv", "count_all_after.csv")])
    plot_exponential(hard)
    plot_cloudflare(hard)
    plot_count_all(hard)

    normal = load_normal()
    megabytes = 50_000_006 / 1e6  # size of the corpus
    tables = {mode: summarise(normal[normal["mode"] == mode], lambda ms: megabytes / (ms / 1e3))
              for mode in ("lines", "count")}
    tables["compile"] = summarise(normal[normal["mode"] == "compile"], lambda us: us)
    plot_throughput(tables)

    (RESULTS / "tables.md").write_text("\n\n".join([
        "# Benchmark tables\n\nWritten by `bench/plot.py` from the CSV files. Don't edit by hand.\n"
        "Each cell is the median, with the slow end (p90 of the time) in brackets; 10 runs each.",
        "## Does each line match? (MB/s)", markdown(*tables["lines"], 0),
        "## Count all matches in the file (MB/s)", markdown(*tables["count"], 0),
        "## Compiling the pattern (microseconds)", markdown(*tables["compile"], 1),
        "## Growth with the length of the text", growth_table(hard),
        "## (a?){n}a{n} on n letters a", exponential_table(hard)]) + "\n")


if __name__ == "__main__":
    main()
