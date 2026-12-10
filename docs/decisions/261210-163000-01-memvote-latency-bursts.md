# mode=auto also serves memory latency and short bursts, on by default

With the PMP running and 0058's `mode=auto`, an M1 Max matched or beat the
PMP-off machine everywhere measured (STREAM, GPU mat-vec, a kernel build,
llama-bench, idle power 1.4 W lower) except memory latency: a pointer
chase took 202 ns per load against 116 ns with the PMP not running,
because it misses the L1D only 1-3 times per 1000 cycles, below the
10-miss bandwidth rule. Short bursts and a thread moving between clusters
also ran partly unvoted. Patch 0059 keeps the work in the existing
sampled policy (10 ms, no per-switch or per-interrupt work) and adds two
rules (docs/pmp-memvote-bursts-latency.md):

- latency: at least 1 miss and fewer than 250 retired instructions per
  1000 cycles asks for the 11/9 step (`lat_kbps` 200 GB/s);
- bursts: a CPU busy for less than half the period is judged if this
  period alone could have held 2M cycles, over the time since its
  counters were last read.

Both on by default, chosen from the measurements: chase 202 -> 106 ns
(below PMP off) for ~20 % less system energy per load; bursts 20 -> 22
GB/s, hopping thread 55 -> 64 GB/s; nothing at idle (three same-boot
pairs within +-0.1 W) or under sha256 on all CPUs; applications equal or
slightly better.

Rejected:
- the 11/7 step for latency (`lat_kbps` 128 GB/s): 142 ns at more energy
  per load than 11/9;
- a shorter sampling period or the event-driven engine for bursts:
  `mode=cpufreq` already exists and costs +0.7 W under compute-bound
  load; the burst rule gets most of the gain at the same 10 ms cost;
- a cluster-level (L2/system cache) miss counter as the latency signal:
  Linux has no driver for Apple's uncore PMU; instructions per cycle is
  the available proxy;
- lowering `mpkc` instead: sha256 itself misses ~1 time per 1000 cycles,
  so a lower bandwidth threshold alone would vote under compute-bound
  load (+0.8-2.3 W).

Tested on one M1 Max only (2026-12-10).
