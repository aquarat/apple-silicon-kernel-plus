#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Draw the apple-ane charts in docs/img/ from docs/data/apple-ane/*.csv.

    scripts/apple-ane-charts.py         write docs/img/apple-ane-<id>.svg and
                                        apple-ane-<id>-dark.svg

Needs matplotlib; docs/apple-ane-performance.md gives the pinned container
command that produced the committed images. Every chart is computed from the
CSV files alone (means and ranges over the measured rounds); nothing is typed
in here except labels. Light and dark images use the colour tokens of
scripts/bench-charts.py so they match the other charts in docs/img/.
"""
import csv
import os
import statistics

import matplotlib

matplotlib.use("svg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.lines import Line2D  # noqa: E402
from matplotlib.patches import Patch  # noqa: E402
from matplotlib.ticker import FixedLocator, FuncFormatter, NullLocator  # noqa: E402

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(TOP, "docs", "data", "apple-ane")
OUT = os.path.join(TOP, "docs", "img")

# Same tokens as scripts/bench-charts.py (validated as adjacent pairs in both
# modes). Each role keeps its colour in every chart: boot level = orange,
# the policy = blue, fixed level 5 = aqua.
THEMES = {
    "light": {
        "surface": "#fcfcfb", "border": "#e1e0d9", "ink": "#0b0b0b",
        "ink2": "#52514e", "muted": "#6f6e69", "grid": "#e1e0d9",
        "axis": "#c3c2b7", "band": "#f3f2ee",
        "blue": "#2a78d6", "orange": "#eb6834", "aqua": "#1baf7a",
    },
    "dark": {
        "surface": "#1a1a19", "border": "#2c2c2a", "ink": "#f0efec",
        "ink2": "#c3c2b7", "muted": "#9b9a94", "grid": "#2c2c2a",
        "axis": "#383835", "band": "#232322",
        "blue": "#3987e5", "orange": "#d95926", "aqua": "#199e70",
    },
}
MODES = [  # (data key, legend label, colour role)
    ("boot", "Boot level (no request)", "orange"),
    ("fixed5", "Fixed level 5", "aqua"),
    ("policy", "Policy: level 5 while busy", "blue"),
]
W = 7.6        # figure width in inches (760 px at 100 dpi, like bench-charts)
DPI = 100
MACHINE = "MacBook Pro 14-inch (M1 Max)"


def read(name):
    with open(os.path.join(DATA, name), newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def style(t):
    plt.rcdefaults()
    plt.rcParams.update({
        "font.family": "sans-serif",
        "font.sans-serif": ["DejaVu Sans"],
        "font.size": 10,
        "svg.fonttype": "path",        # same glyphs everywhere, no font lookup
        "svg.hashsalt": "apple-ane-charts",
        "figure.facecolor": t["surface"],
        "axes.facecolor": t["surface"],
        "axes.edgecolor": t["axis"],
        "axes.labelcolor": t["ink2"],
        "axes.linewidth": 0.8,
        "text.color": t["ink"],
        "xtick.color": t["muted"],
        "ytick.color": t["ink"],
        "xtick.labelsize": 9,
        "ytick.labelsize": 9.5,
        "xtick.major.size": 0,
        "ytick.major.size": 0,
        "grid.color": t["grid"],
        "grid.linewidth": 0.8,
        "legend.frameon": False,
        "legend.fontsize": 9.5,
        "hatch.linewidth": 0.8,
    })


def frame(fig, t, title, subtitle, source):
    """Title, subtitle and source line at fixed positions (inches from the top)."""
    h = fig.get_figheight()
    fig.text(0.2 / W, 1 - 0.32 / h, title, fontsize=13, fontweight="bold",
             color=t["ink"], va="baseline")
    fig.text(0.2 / W, 1 - 0.55 / h, subtitle, fontsize=9.5, color=t["ink2"],
             va="baseline")
    fig.text(0.2 / W, 0.12 / h, source, fontsize=8.5, color=t["muted"],
             va="baseline")
    fig.patches.append(plt.Rectangle((0.002, 0.002), 0.996, 0.996, transform=fig.transFigure,
                                     fill=False, edgecolor=t["border"], linewidth=1))


def clean(ax, t, grid_axis="x"):
    for s in ("top", "right", "left"):
        ax.spines[s].set_visible(False)
    ax.spines["bottom"].set_color(t["axis"])
    ax.grid(True, axis=grid_axis, zorder=0)
    ax.set_axisbelow(True)


def save(fig, cid, mode):
    os.makedirs(OUT, exist_ok=True)
    name = f"apple-ane-{cid}{'' if mode == 'light' else '-dark'}.svg"
    fig.savefig(os.path.join(OUT, name), format="svg", dpi=DPI,
                facecolor=fig.get_facecolor(), metadata={"Date": None})
    plt.close(fig)
    print(f"wrote docs/img/{name}")


def ms(v):
    return f"{v:.1f}"


def mj(v):
    return f"{v:,.0f}"


def log2_axis(ax, ticks):
    ax.set_xscale("log", base=2)
    ax.xaxis.set_major_locator(FixedLocator(ticks))
    ax.xaxis.set_minor_locator(NullLocator())
    ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}"))


# --- 1. event queues --------------------------------------------------------

def chart_eio_queues(t):
    q = {r["case"]: r for r in read("eio-queues.csv")}
    runs = {r["run"]: r for r in read("eio-runs.csv")}
    rows = [  # label, line 0, line 1
        ("Lab: first poll delayed 20 ms", q["first poll delayed 20 ms (lab)"]["line0"],
         q["first poll delayed 20 ms (lab)"]["line1"]),
        ("Lab: first poll delayed 50 ms", q["first poll delayed 50 ms (lab)"]["line0"],
         q["first poll delayed 50 ms (lab)"]["line1"]),
        ("Lab: first poll after the job ended", q["first poll after the job ended (lab)"]["line0"],
         q["first poll after the job ended (lab)"]["line1"]),
        ("Failing call, no other load", runs["limit64-noload"]["largest_queue_line0"],
         runs["limit64-noload"]["largest_queue_line1"]),
        ("Failing call, CPU contention", runs["limit64-contention"]["largest_queue_line0"],
         runs["limit64-contention"]["largest_queue_line1"]),
        ("CPU contention, 300 s (lab: drain)", runs["drain-contention"]["largest_queue_line0"],
         runs["drain-contention"]["largest_queue_line1"]),
        ("60-min soak, driver fix", runs["soak-driverfix"]["largest_queue_line0"],
         runs["soak-driverfix"]["largest_queue_line1"]),
        ("15-min soak at level 5, driver fix", runs["soak-driverfix-level5"]["largest_queue_line0"],
         runs["soak-driverfix-level5"]["largest_queue_line1"]),
        ("60-min soak, terminal event only", runs["soak-programfix"]["largest_queue_line0"],
         runs["soak-programfix"]["largest_queue_line1"]),
    ]
    depth0 = float(q["hardware queue depth"]["line0"])
    depth1 = float(q["hardware queue depth"]["line1"])
    old = float(q["driver limit before the fix"]["line1"])
    posted = float(q["events requested per call (2339-task program)"]["line1"])

    h = 4.7
    fig = plt.figure(figsize=(W, h), dpi=DPI)
    ax = fig.add_axes([2.75 / W, 0.62 / h, (W - 3.15) / W, (h - 1.62) / h])
    clean(ax, t)
    log2_axis(ax, [1, 4, 16, 64, 256, 2048])
    ax.set_xlim(0.7, 4096)
    n = len(rows)
    ax.set_ylim(n - 0.4, -0.75)
    ax.axvspan(old, depth1, color=t["band"], zorder=0, lw=0)
    for x in (old, depth1):
        ax.axvline(x, color=t["axis"], lw=1, zorder=1)
    ax.text((old * depth1) ** 0.5, -0.55, f"above {old:.0f}: -EIO before the fix",
            fontsize=8.5, color=t["ink2"], va="center", ha="center")
    for i, (_, l0, l1) in enumerate(rows):
        if l0:
            ax.plot(float(l0), i - 0.13, "o", ms=6.5, color=t["aqua"], zorder=3,
                    mec=t["surface"], mew=1)
        if l1:
            ax.plot(float(l1), i + 0.13, "o", ms=6.5, color=t["blue"], zorder=4,
                    mec=t["surface"], mew=1)
            ax.text(float(l1) * 1.22, i + 0.13, f"{float(l1):,.0f}", fontsize=8.5,
                    color=t["ink2"], va="center")
    for y in (2.5, 5.5):
        ax.axhline(y, color=t["grid"], lw=0.8)
    ax.set_yticks(range(n))
    ax.set_yticklabels([r[0] for r in rows])
    ax.set_xlabel("Completion events queued on the line when the driver checked (log scale)",
                  fontsize=9, color=t["ink2"])
    ax.legend(handles=[
        Line2D([], [], marker="o", ls="", ms=6.5, color=t["blue"], label=f"Line 1 (depth {depth1:,.0f})"),
        Line2D([], [], marker="o", ls="", ms=6.5, color=t["aqua"], label=f"Line 0 (depth {depth0:.0f})"),
    ], loc="lower left", bbox_to_anchor=(-0.02, 1.0), ncol=2, handletextpad=0.3,
        columnspacing=1.2)
    frame(fig, t, "Why the driver returned -EIO",
          f"A {posted:,.0f}-task program asked for {posted:,.0f} events per line per call; "
          "line 1 legitimately queues up to 2,048.",
          f"Data: docs/data/apple-ane/eio-queues.csv, eio-runs.csv · {MACHINE}")
    return fig


# --- 2. calls to first failure ----------------------------------------------

def chart_eio_runs(t):
    runs = {r["run"]: r for r in read("eio-runs.csv")}
    rows = [
        ("Before: limit 64, no other load", "limit64-noload"),
        ("Before: limit 64, CPU contention", "limit64-contention"),
        ("Driver fix, 60 min", "soak-driverfix"),
        ("Program fix, 60 min", "soak-programfix"),
        ("Driver fix at level 5, 15 min", "soak-driverfix-level5"),
        ("Program fix, CPU contention, 300 s", "programfix-contention"),
    ]
    h = 3.6
    fig = plt.figure(figsize=(W, h), dpi=DPI)
    ax = fig.add_axes([2.75 / W, 0.62 / h, (W - 3.15) / W, (h - 1.55) / h])
    clean(ax, t)
    ax.set_xscale("log")
    ax.xaxis.set_major_locator(FixedLocator([1, 10, 100, 1000, 10000, 100000]))
    ax.xaxis.set_minor_locator(NullLocator())
    ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}"))
    ax.set_xlim(0.8, 1500000)
    ax.set_ylim(len(rows) - 0.5, -0.6)
    for i, (_, key) in enumerate(rows):
        r = runs[key]
        calls, fails = int(r["calls"]), int(r["failures"])
        c = t["orange"] if fails else t["blue"]
        ax.plot([1, calls], [i, i], color=c, lw=2, solid_capstyle="round", zorder=2)
        ax.plot(calls, i, "X" if fails else "o", ms=8 if fails else 7, color=c,
                mec=t["surface"], mew=1, zorder=3)
        label = (f"-EIO at call {int(r['first_failure_call']):,}" if fails
                 else f"{calls:,}")
        ax.text(calls * 1.5, i, label, fontsize=8.5, color=t["ink2"], va="center")
    ax.axhline(1.5, color=t["grid"], lw=0.8)
    ax.set_yticks(range(len(rows)))
    ax.set_yticklabels([r[0] for r in rows])
    ax.set_xlabel("Calls of the 2,339-task program (log scale)", fontsize=9, color=t["ink2"])
    ax.legend(handles=[
        Line2D([], [], marker="X", ls="", ms=8, color=t["orange"], label="Stopped at the first -EIO"),
        Line2D([], [], marker="o", ls="", ms=7, color=t["blue"], label="Completed with 0 failures"),
    ], loc="lower left", bbox_to_anchor=(-0.02, 1.0), ncol=2, handletextpad=0.3, columnspacing=1.2)
    frame(fig, t, "Reproduction before the fix, soaks after it",
          "Each run stopped at its first failure. Either fix alone removes the failure.",
          f"Data: docs/data/apple-ane/eio-runs.csv · {MACHINE}")
    return fig


# --- shared: grouped horizontal bars with a min-max whisker -----------------

def grouped_bars(ax, t, cats, series, values, fmt, bar=0.24, gap=0.03):
    """values[(cat, key)] = list of per-round values; bar = mean, whisker = range."""
    k = len(series)
    for ci, c in enumerate(cats):
        for si, (key, _, role) in enumerate(series):
            v = values.get((c, key))
            if not v:
                continue
            y = ci + (si - (k - 1) / 2) * (bar + gap)
            m = statistics.fmean(v)
            ax.barh(y, m, height=bar, color=t[role], zorder=2, linewidth=0)
            lo, hi = min(v), max(v)
            if hi > lo:
                ax.plot([lo, hi], [y, y], color=t["ink2"], lw=1, zorder=3)
                for x in (lo, hi):
                    ax.plot([x, x], [y - bar * 0.28, y + bar * 0.28], color=t["ink2"], lw=1, zorder=3)
            ax.text(max(hi, m, 0) + ax.get_xlim()[1] * 0.015, y, fmt(m), fontsize=8.5,
                    color=t["ink2"], va="center")
    ax.set_yticks(range(len(cats)))
    ax.set_ylim(len(cats) - 0.5, -0.5)


def policy_values(rows, run, metric, modes):
    out = {}
    for r in rows:
        if r["run"] != run:
            continue
        mode = "policy" if r["mode"] == modes.get("policy") else r["mode"]
        cat = r["model"] if run == "back-to-back" else r["gap_s"]
        out.setdefault((cat, mode), []).append(float(r[metric]))
    return out


# --- 3. back-to-back --------------------------------------------------------

def chart_level_steady(t):
    rows = read("policy-blocks.csv")
    cats = ["recognizer", "detector"]
    panels = [("p50_ms", "Latency per call, p50 (ms)", 32),
              ("gross_mJ_per_call", "Energy per call, gross (mJ)", 260),
              ("above_idle_mJ_per_call", "Energy per call, above idle (mJ)", 130)]
    h = 3.5
    fig = plt.figure(figsize=(W, h), dpi=DPI)
    left, right, gap = 1.05, 0.25, 0.3
    pw = (W - left - right - 2 * gap) / 3
    for pi, (metric, label, xmax) in enumerate(panels):
        ax = fig.add_axes([(left + pi * (pw + gap)) / W, 0.62 / h, pw / W, (h - 1.62) / h])
        clean(ax, t)
        ax.set_xlim(0, xmax)
        grouped_bars(ax, t, cats, MODES,
                     policy_values(rows, "back-to-back", metric, {"policy": "policy_hold250"}),
                     ms if metric == "p50_ms" else mj)
        ax.set_yticklabels(["Recognizer", "Detector"] if pi == 0 else [])
        ax.set_xlabel(label, fontsize=9, color=t["ink2"])
        ax.xaxis.set_major_locator(FixedLocator([0, xmax / 2, xmax]))
        ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:g}"))
    fig.legend(handles=[Patch(color=t[r], label=lab) for _, lab, r in MODES],
               loc="upper left", bbox_to_anchor=(0.16 / W, 1 - 0.68 / h), ncol=3,
               handlelength=1, handletextpad=0.4, columnspacing=1.2)
    frame(fig, t, "Back-to-back calls: boot level, level 5 and the policy",
          "Bars: mean of 3 rotated rounds of 16 s; whiskers: lowest and highest round.",
          f"Data: docs/data/apple-ane/policy-blocks.csv (run back-to-back) · {MACHINE}")
    return fig


# --- 4. calls separated by idle gaps ----------------------------------------

def chart_level_gaps(t):
    rows = read("policy-blocks.csv")
    cats = ["0.1", "1.0", "5.0"]
    series = [("boot", "Boot level (no request)", "orange"),
              ("fixed5", "Fixed level 5", "aqua"),
              ("policy", "Policy, 50 ms hold (default)", "blue")]
    panels = [("p50_ms", "Latency per call, p50 (ms)", (0, 30)),
              ("above_idle_mJ_per_call", "Energy per call incl. its gap, above idle (mJ)", (-500, 4000))]
    h = 3.6
    fig = plt.figure(figsize=(W, h), dpi=DPI)
    left, right, gap = 1.05, 0.25, 0.35
    pw = (W - left - right - gap) / 2
    for pi, (metric, label, lim) in enumerate(panels):
        ax = fig.add_axes([(left + pi * (pw + gap)) / W, 0.62 / h, pw / W, (h - 1.62) / h])
        clean(ax, t)
        ax.set_xlim(*lim)
        grouped_bars(ax, t, cats, series,
                     policy_values(rows, "gaps", metric, {"policy": "policy_hold50"}),
                     ms if metric == "p50_ms" else mj)
        ax.set_yticklabels(["0.1 s gaps", "1 s gaps", "5 s gaps"] if pi == 0 else [])
        if lim[0] < 0:
            ax.axvline(0, color=t["axis"], lw=1, zorder=1)
        ax.set_xlabel(label, fontsize=9, color=t["ink2"])
        ticks = [0, 10, 20, 30] if pi == 0 else [0, 1000, 2000, 3000, 4000]
        ax.xaxis.set_major_locator(FixedLocator(ticks))
        ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}"))
    fig.legend(handles=[Patch(color=t[r], label=lab) for _, lab, r in series],
               loc="upper left", bbox_to_anchor=(0.16 / W, 1 - 0.68 / h), ncol=3,
               handlelength=1, handletextpad=0.4, columnspacing=1.2)
    frame(fig, t, "Recognizer calls separated by idle gaps",
          "Bars: mean of 2 runs; whiskers: both runs. At 5 s gaps the energy spread is about ±300 mJ.",
          f"Data: docs/data/apple-ane/policy-blocks.csv (run gaps) · {MACHINE}")
    return fig


# --- 5. idle power ----------------------------------------------------------

def chart_idle(t):
    rows = read("idle-power.csv")
    states = [("never", "Never raised since boot"),
              ("after-release", "After a burst, level released"),
              ("engine-on", "Engine powered, boot level"),
              ("l5-held", "Engine powered, level 5 held")]
    vals = {}
    for r in rows:
        vals.setdefault((r["state"], "w"), []).append(float(r["mean_W"]))
    h = 2.9
    fig = plt.figure(figsize=(W, h), dpi=DPI)
    ax = fig.add_axes([2.6 / W, 0.62 / h, (W - 3.0) / W, (h - 1.35) / h])
    clean(ax, t)
    ax.set_xlim(0, 6)
    grouped_bars(ax, t, [s for s, _ in states], [("w", "", "blue")], vals,
                 fmt=lambda v: f"{v:.2f} W", bar=0.55)
    ax.set_yticklabels([lab for _, lab in states])
    ax.xaxis.set_major_locator(FixedLocator([0, 1, 2, 3, 4, 5, 6]))
    ax.set_xlabel("Whole-machine power at idle, 60 s mean (W)", fontsize=9, color=t["ink2"])
    frame(fig, t, "Idle power by level state",
          "Bars: mean of 2 rounds; whiskers: both rounds. Release returns the machine to its idle.",
          f"Data: docs/data/apple-ane/idle-power.csv · {MACHINE}")
    return fig


CHARTS = [("eio-queues", chart_eio_queues), ("eio-runs", chart_eio_runs),
          ("level-steady", chart_level_steady), ("level-gaps", chart_level_gaps),
          ("idle-power", chart_idle)]


def main():
    for cid, fn in CHARTS:
        for mode in ("light", "dark"):
            t = THEMES[mode]
            style(t)
            save(fn(t), cid, mode)


if __name__ == "__main__":
    main()
