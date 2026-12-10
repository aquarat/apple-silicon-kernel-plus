#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Summarise a run-policies.sh result directory as Markdown tables.

    summarize.py RESULTS_DIR [--csv FILE]

Per workload, one row per policy, means over rounds:
- the workload's numbers (GB/s, ops/s, usecs/op, sha256 kB/s),
- mean SMC total system power (W) over the run,
- slot writes/s: changes of the clusters' requests (sum over clusters;
  an upper bound on PMP dashboard writes),
- voted %: time with a request held, summed over clusters, as % of the run,
- kicks/s and worker runs/s of the event-driven engine, ticks/s (PMU
  overflow "ticks") and switches/s (context switches seen by its probe),
  em updates (energy model rewrites).
"""
import csv
import os
import re
import statistics
import sys
from collections import defaultdict

NUM = r"([0-9.]+)"


def workload_metrics(name, text):
    m = {}
    if name.startswith("stream"):
        for k in ("copy_best", "triad_best", "copy_mean", "triad_mean"):
            r = re.search(k + " " + NUM, text)
            if r:
                m[k] = float(r.group(1))
    elif name.startswith("bursts"):
        r = re.search(r"burst_mean " + NUM + r" first_[0-9.]+ms_mean " + NUM, text)
        if r:
            m["burst_GBs"], m["first_ms_GBs"] = float(r.group(1)), float(r.group(2))
        r = re.search(r"e_share " + NUM, text)
        if r:
            m["e_share"] = float(r.group(1))
    elif name == "migrate":
        firsts = [float(x) for x in re.findall(r"first " + NUM, text)]
        stays = [float(x) for x in re.findall(r"stay " + NUM, text)]
        for i, (f, s) in enumerate(zip(firsts, stays)):
            m["c%d_first" % i], m["c%d_stay" % i] = f, s
    elif name.startswith("matvec"):
        r = re.search(r"best " + NUM + r" mean " + NUM, text)
        if r:
            m["best_GBs"], m["mean_GBs"] = float(r.group(1)), float(r.group(2))
    elif name == "sha256x10":
        r = re.findall(r"^sha256\s+(.*)$", text, re.M)
        if r:
            vals = [v.rstrip("k") for v in r[-1].split()]
            try:
                m["16k_kBs"] = float(vals[-1])
            except ValueError:
                pass
    elif name.startswith("chase"):
        r = re.search(r"ns_per_load " + NUM, text)
        if r:
            m["ns_load"] = float(r.group(1))
    elif name == "pipe":
        r = re.search(r"([0-9.]+) usecs/op", text) or re.search(r"usecs_per_op " + NUM, text)
        if r:
            m["usecs_op"] = float(r.group(1))
    return m


def power_mean(path):
    vals = []
    try:
        with open(path) as f:
            for line in f:
                p = line.split()
                if len(p) == 2:
                    vals.append(int(p[1]) / 1e6)
    except OSError:
        return None
    # drop the first and last second (start-up, wind-down)
    vals = vals[10:-10] if len(vals) > 40 else vals
    return statistics.mean(vals) if vals else None


def stats_metrics(path):
    m = {}
    try:
        text = open(path).read()
    except OSError:
        return m
    eng = re.search(r"^engine .* ms (\d+) ticks (\d+) switches (\d+) kicks (\d+) "
                    r"worker_runs (\d+)(?: em_updates (\d+))?", text, re.M)
    if not eng:
        return m
    ms = max(int(eng.group(1)), 1)
    writes = sum(int(x) for x in re.findall(r"^cluster\d+ cpus .* slot_writes (\d+)", text, re.M))
    voted = sum(int(x) for x in re.findall(r"^cluster\d+ cpus .* ms_voted (\d+)", text, re.M))
    m["writes_s"] = writes * 1000.0 / ms
    m["voted_pct"] = voted * 100.0 / ms
    m["ticks_s"] = int(eng.group(2)) * 1000.0 / ms
    m["switches_s"] = int(eng.group(3)) * 1000.0 / ms
    m["kicks_s"] = int(eng.group(4)) * 1000.0 / ms
    m["worker_s"] = int(eng.group(5)) * 1000.0 / ms
    if eng.group(6) is not None:
        m["em_updates"] = int(eng.group(6))
    return m


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    top = sys.argv[1]
    rows = defaultdict(lambda: defaultdict(list))   # (workload, policy) -> key -> values
    policies, workloads = [], []
    for policy in sorted(os.listdir(top)):
        pdir = os.path.join(top, policy)
        if not os.path.isdir(pdir):
            continue
        for rnd in sorted(os.listdir(pdir)):
            rdir = os.path.join(pdir, rnd)
            for fn in sorted(os.listdir(rdir)):
                if not fn.endswith(".out"):
                    continue
                w = fn[:-4]
                text = open(os.path.join(rdir, fn)).read()
                vals = workload_metrics(w, text)
                pw = power_mean(os.path.join(rdir, w + ".power"))
                if pw is not None:
                    vals["W"] = pw
                vals.update(stats_metrics(os.path.join(rdir, w + ".stats")))
                for k, v in vals.items():
                    rows[(w, policy)][k].append(v)
                if policy not in policies:
                    policies.append(policy)
                if w not in workloads:
                    workloads.append(w)
    out_csv = None
    if "--csv" in sys.argv:
        out_csv = csv.writer(open(sys.argv[sys.argv.index("--csv") + 1], "w", newline=""))
        out_csv.writerow(["workload", "policy", "metric", "mean", "n", "values"])
    for w in workloads:
        keys = []
        for p in policies:
            for k in rows[(w, p)]:
                if k not in keys:
                    keys.append(k)
        if not keys:
            continue
        print("\n### %s\n" % w)
        print("| policy | " + " | ".join(keys) + " |")
        print("|---" * (len(keys) + 1) + "|")
        for p in policies:
            if (w, p) not in rows:
                continue
            cells = []
            for k in keys:
                v = rows[(w, p)].get(k)
                cells.append("%.2f" % statistics.mean(v) if v else "")
                if v and out_csv:
                    out_csv.writerow([w, p, k, statistics.mean(v), len(v), " ".join("%g" % x for x in v)])
            print("| %s | %s |" % (p, " | ".join(cells)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
