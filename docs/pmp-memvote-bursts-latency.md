# CPU memory votes: short bursts and memory latency in `mode=auto`

| | |
|---|---|
| patch | `0059-soc-apple-cpu-memvote-Judge-short-bursts-and-memory-.patch` |
| builds on | 0034 (`mode=auto`, [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md)), 0054-0058 ([pmp-memdemand.md](pmp-memdemand.md)) |
| config | none new |
| default | on: `burst_kcyc=2000`, `lat_ipkc=250` (`lat_mpkc=1`, `lat_kbps=200000000`); both `0` give back 0058's `mode=auto` |
| tests | [tests/pmp-memdemand/](../tests/pmp-memdemand/README.md): new workloads `chase`, `chase-e` |
| status | tested on an M1 Max (14-inch MacBook Pro, t6001) with the PMP running, kernel 7.3.7 plus4 + this patch as a module, one-shot boots with the plus4 PMP device tree ([Measurements](#measurements)) |

## What was missing

With the PMP running, `apple-cpu-memvote`'s default policy (`mode=auto`)
gives streaming code full memory bandwidth and costs nothing at idle or
under compute-bound load. Two kinds of memory-bound code still ran at the
PMP's lowest fabric/DRAM state (fabric 3 / DRAM controller 7) on an M1 Max:

- **Short bursts.** The policy looks at each CPU every 10 ms and judges
  only CPUs busy for at least `busy_pct` (50 %) of the period at no less
  than `freq_pct` (60 %) of their maximum frequency at the moment of the
  sample. A 5 ms burst every 55 ms is never both: half a period at most,
  and the sample usually comes after the burst, when schedutil has let
  the frequency drop. The 0054-0058 test rounds measured those bursts at
  `off`'s bandwidth (20.2 against 20.5 GB/s; `force` 25.2).
- **Memory latency.** A dependent chain of DRAM loads (pointer chasing, a
  tree or hash-table walk) misses the L1D only once per load latency: 1-3
  misses per 1000 cycles, far below `mpkc` (10). It still spends almost
  all its time waiting. At the lowest state a load takes ~203-214 ns,
  against ~113 ns at 11/9 ([pmp-memdemand.md](pmp-memdemand.md),
  "Measured PMP behaviour").

## What the patch does

Both rules are part of `mode=auto` and run in its 10 ms work item; nothing
new runs per context switch or per interrupt.

**Bursts (`burst_kcyc`).** A CPU busy for less than `busy_pct` of the
period (or busy enough but slow at the moment of the sample) is still
judged if, at its maximum frequency, its busy time in this period could
have held `burst_kcyc` thousand cycles. It is then judged over the time
since its counters were last read: it must have run at least `burst_kcyc`
thousand active cycles, at an average frequency (active cycles over busy
time) of at least `freq_pct`, and pass the usual `mpkc` test. CPUs below
the threshold keep their counter baseline (the cycle counter stops while
the CPU idles), so a burst inside one period after idle ones is judged
instead of being taken as a new baseline. A periodic burst gets the
request from its first period on and keeps it through `hold_ms`;
housekeeping wake-ups, which never run that many cycles in one period,
are not read at all (no IPI).

**Latency (`lat_ipkc`, `lat_mpkc`, `lat_kbps`).** A third counter per CPU
counts retired instructions (`INST_ALL`). A CPU with at least `lat_mpkc`
L1D load misses per 1000 cycles that retires fewer than `lat_ipkc`
instructions per 1000 cycles is latency-bound, and its cluster asks for
`lat_kbps`. Compute-bound code (sha256: ~1 miss and several instructions
per cycle) and cache-resident code never look like that; a dependent load
chain retires a few instructions per 200 ns. The counter exists only while
the PMP runs, in `mode=auto`, with the rule on (machines without the PMP
running keep 0058's two counters per CPU); a counter perf could not schedule (it stops counting) is
never read as "no instructions".

**Requests.** A cluster asks for `bw_kbps` while it has `min_cpus`
bandwidth-bound CPUs and keeps that request for its hold time (0034's
rule, unchanged); otherwise it asks for `lat_kbps` while it has
latency-bound CPUs, kept the same way; otherwise for nothing. The hold is
`hold_ms`, or `e_hold_ms` for efficiency clusters (0058).

With `burst_kcyc=0` and `lat_ipkc=0` the policy is exactly 0034/0058's:
the same CPUs read, the same counters, the same decisions.

## Parameters

Under `/sys/module/apple_cpu_memvote/parameters/`, writable at run time:

| parameter | default | meaning |
|---|---|---|
| `burst_kcyc` | 2000 (~0.6 ms at 3.2 GHz) | judge CPUs busy for less than `busy_pct` that could have run this many thousand cycles in the period; 0: off |
| `lat_ipkc` | 250 | a CPU retiring fewer instructions per 1000 cycles than this ... ; 0: off |
| `lat_mpkc` | 1 | ... with at least this many L1D load misses per 1000 cycles is latency-bound |
| `lat_kbps` | 200000000 (fabric 11 / DRAM 9) | what a latency-bound cluster asks for (the provider's steps: <= 64 GB/s fabric 7 / DRAM 7, <= 128 GB/s 11/7, above 11/9) |

The device's `stats` attribute now also shows, per cluster, the request
in place (`kbps`) and how many periods asked by reason (`bw_samples`,
`lat_samples`, `burst_samples`).

## Measurements

Machine: 14-inch MacBook Pro, M1 Max (t6001), on AC with the battery
full, backlight fixed, desktop session idle. Kernel 7.3.7 `plus4`
(0001-0058, 0060-0075) booted once-only from an m1n1 stage 2 carrying the
plus4 j314c tree with the PMP enabled (`apple-pmp-enable`'s candidate
row; it has the GPU's `report@9`); 0059 loaded as the module in place of
the stock one. Power is SMC "Total System Power".

**Policies on one boot** (`tests/pmp-memdemand`, `run-policies.sh -r 1
-d 20`; `auto` = 0058's policy, `force` = all clusters at 11/9 all the
time, `off` = no requests; the PMP is running in every row):

| workload | `auto` (0058) | + bursts | + latency | + latency at 11/7 | both (0059 default) | `force` | `off` |
|---|---|---|---|---|---|---|---|
| chase, P core, ns per load (W) | 202.4 (6.72) | 202.4 (6.74) | 107.0 (10.10) | 141.6 (8.33) | **107.0 (10.00)** | 106.9 (9.95) | 202.3 (6.59) |
| chase, E core, ns per load (W) | 221.9 (5.66) | 221.9 (5.69) | 119.4 (8.76) | 163.1 (7.20) | **119.4 (8.73)** | 119.1 (8.69) | 221.3 (5.51) |
| 5 ms bursts every 55 ms, GB/s (W) | 20.1 (5.71) | 22.3 (6.00) | 20.2 (5.73) | 20.3 (5.92) | **22.2 (6.12)** | 25.6 (6.71) | 20.1 (5.49) |
| thread moving between P clusters every 50 ms, first/stay GB/s | 55.6 / 54.7 | 65.0 / 63.5 | 56.0 / 54.8 | 55.0 / 54.8 | **63.7 / 61.5** | 67.2 / 66.9 | 25.8 / 25.2 |
| STREAM 1 thread copy/triad GB/s | 75.2 / 81.5 | 75.4 / 80.7 | 75.4 / 81.6 | 75.4 / 81.5 | 75.2 / 80.7 | 75.1 / 81.2 | 25.1 / 29.5 |
| STREAM 10 threads copy/triad GB/s | 148.7 / 151.3 | 148.4 / 151.5 | 148.5 / 151.6 | 148.5 / 151.2 | 148.1 / 151.1 | 147.6 / 150.7 | 50.6 / 58.0 |
| f16 mat-vec, all CPUs, GB/s | 103.8 | 103.4 | 103.5 | 103.1 | 103.7 | 103.2 | 44.3 |
| sha256 on all CPUs, W (request time) | 34.13 (0 %) | 34.27 (0.1 %) | 34.21 (0.2 %) | 34.28 (0.6 %) | 34.27 (0.1 %) | 36.15 | 34.12 |
| idle, W | 5.01 | 5.04 | 4.99 | 5.01 | 5.09 | 5.44 | 4.96 |

- **Latency:** the chase gets `force`'s latency, below the 116 ns of the
  same machine with the PMP not running. The power goes up while it runs
  (+3.3 W system), but each load takes half the time: about 1.36 uJ of
  system energy per load at the lowest state against 1.07 uJ with the
  request (~20 % less). The cheaper 11/7 step (`lat_kbps=128000000`) gives
  142 ns at ~1.18 uJ per load: worse on both counts, hence 11/9.
- **Bursts:** about two thirds of the way from `auto` to `force` for the
  5 ms bursts, and nearly `force`'s bandwidth for a thread hopping between
  clusters, for less energy per byte (0.267 against 0.282 J/GB in the
  hopping test). Unpinned bursts (`bursts-free`, which EAS puts on the E
  cluster 99 % of the time) stay at ~11 GB/s in every row, `force`
  included: there the E core, not the fabric, is the limit.
- **Idle and compute-bound load:** the one-round `idle` row above moved
  by 0.08 W with both rules, so idle was measured again in three
  interleaved same-boot pairs of 120 s (rules on, then off): +0.10,
  +0.13 and -0.01 W, while the machine's idle power drifted down by
  0.46 W over the run, so the difference is within +-0.1 W; requests were
  in place 0.14-0.41 % of the time. sha256 on all CPUs: no requests.

**Applications** (the full benchmark set on the same boot, 0058 `auto`
against 0059 defaults; the same set with the PMP not running for
reference):

| | PMP off | 0058 `auto` | 0059 |
|---|---|---|---|
| pointer chase P 256 MiB / P 32 MiB / E 256 MiB, ns | 116 / 51 / 130 | 203 / 92 / 222 | **106 / 42 / 118** |
| STREAM 10 threads copy/triad GB/s | 110 / 132 | 156 / 162 | 157 / 163 |
| GPU mat-vec f32/f16/bf16/q4_0 GB/s | 168/215/239/146 | 170/223/266/154 | 169/225/266/153 |
| `make -j10 Image` (arm64 defconfig), s / kJ | 167.2 / 7.49 | 163.5 / 7.55 | 162.4 / 7.56 |
| llama-bench Qwen3.6-35B-A3B Q2_K, GPU pp512 / tg128 t/s | 220.2 / 26.2 | 226.3 / 28.0 | 226.2 / 28.3 |
| llama-bench same model, CPU (8 threads) tg64 t/s | 16.9 | 17.0 | 18.1 |

The 32 MiB chase fits the system cache (48 MB) and still waits for the
fabric, so it asks too, and gains as much.

**Soak:** one hour of mixed load with 0059's defaults on the same boot
(12 cycles of STREAM, the pointer chase, bursts, GPU mat-vec, llama-bench,
a kernel build and two minutes idle): no warning, DART fault or PMP
error; the chase stayed at 106 ns and the kernel build at 161.7-162.8 s
in every cycle. The boot ran ~3 h in all without a kernel message
beyond the known boot-time `iommu.c:656` probe race of this kernel.

## Limitations

- An isolated burst (no burst within `hold_ms` before it) still runs at
  the lowest state for up to one period: the policy samples every 10 ms.
  The event-driven engine (`mode=cpufreq`) reacts within ~1 ms, at a
  power cost under compute-bound load ([pmp-memdemand.md](pmp-memdemand.md)).
- The latency rule cannot tell DRAM misses from L2 misses that hit the
  system cache: Linux has no driver for the cluster-level (uncore) PMU,
  so the L1D miss rate and the instruction rate are all it sees. A chain
  that stays in the 48 MB system cache asks too (measured below).
- Measured on one M1 Max (t6001). t6000 runs the same code; t6002's six
  clusters are handled the same way, untested.

## Upstream status and provenance

Not submitted. This project's work, `GPL-2.0-only OR MIT` like 0034. The
counters are Asahi's `apple_m1_cpu_pmu` events (`CORE_ACTIVE_CYCLE`,
`INST_ALL`, `L1D_CACHE_MISS_LD`); no Apple code or data.
