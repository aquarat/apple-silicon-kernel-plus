# PMP vote policies: hardware test kit

For patches 0050-0058 (`apple-cpu-memvote` policies; design in
[docs/pmp-memdemand.md](../../docs/pmp-memdemand.md)). Everything here is
for an M1 Pro/Max (t6000/t6001; t6002 untested) **with the PMP running**
and a kernel with those patches. Without the PMP, `vote_stats` shows
`pmp 0` and the scripts stop: nothing to measure.

| file | what |
|---|---|
| `run-policies.sh` | cycles the policies of `policies.conf` over the workloads, records results, power, vote statistics |
| `policies.conf` | the policies (parameter sets) to compare |
| `summarize.py` | one Markdown table per workload, a row per policy (means over rounds); `--csv` for the raw values |
| `memvote-hint` | `memvote-hint -- cmd`: mark the process memory-bound (hint_pid), then exec `cmd` |
| `workloads/` | `stream` (copy/triad), `membursts` (short bursts), `migrate` (one thread hopping clusters), `matvec` (llama.cpp-like f32/f16 GEMV), `pipebench` (context switches; `perf bench sched pipe` is used if installed) |

Needs: root, gcc, make, openssl (`openssl speed` for the compute-bound
load), python3, optionally perf. Build: `make -C workloads` (the script does
it).

## Before measuring

- The machine on AC, battery full, fixed backlight, no other load, the
  desktop idle or stopped; let it settle a few minutes after boot.
- Check the PMP runs and the driver is there:
  `cat /sys/bus/platform/drivers/apple-cpu-memvote/*/vote_stats`
  (last line `engine ... pmp 1 ...`).
- Note the defaults (`grep . /sys/module/apple_cpu_memvote/parameters/*`):
  mode=auto, hint=0, em=0 must be the boot state, and with mode=auto the
  engine must be idle (`armed 0`, `ticks 0`, `switches 0`).

## Running

```
sudo ./run-policies.sh -r 2 -d 30          # all policies, all workloads, 2 rounds
sudo ./run-policies.sh -P auto,task -w stream1,migrate -r 4
python3 summarize.py results/<date>
```

Rounds alternate the policy order. Each run resets `vote_stats` first and
saves, under `results/<date>/<policy>/r<round>/`: `<workload>.out` (the
workload's own numbers), `.power` (SMC "Total System Power", 10 Hz,
microwatts), `.stats` (`vote_stats` after the run, and every parameter
in force), `.icc` (the interconnect summary, if debugfs is mounted).

Each policy row starts from the same base: every tunable is reset to its
value at the start of the run, with the policy switches at `mode=auto
hint=0 em=0 em_model=static auto_e_hold=1` (the defaults), no `freq_map` and no
`hint_cgroups`; then only the row's overrides are applied, so one row's
values never leak into the next. Start the run on default parameters
(a freshly loaded module) unless you mean to change the base. A row that
names a parameter the kernel lacks, or a value it refuses, is skipped with
an error. The starting values are restored at the end.

Workloads (`-w`): `idle` (sleep), `stream1` (one thread on a P core),
`stream1e` (one thread on an E core), `stream10` (all CPUs), `sha256x10`
(compute-bound, all CPUs: a request here only costs power), `bursts` (5 ms
of copying every 55 ms on a P core: reaction time), `bursts-free` (the
same, unpinned: each wake-up is a placement decision; `e_share` is the
share of bursts on the E cluster, for `em=1`), `migrate` (one copying
thread moving between one CPU per cluster every 50 ms: does the request
follow?), `matvec` (f16 GEMV on all CPUs, 117 MB of weights per step,
memory-bound like llama.cpp token generation), `matvec1` (one thread),
`pipe` (context-switch cost on one CPU: the price of the task policy's
probe), `chase` and `chase-e` (one dependent DRAM load at a time on a P or
an E core, 256 MiB: latency-bound at 1-3 L1D misses per 1000 cycles, which
only 0059's latency rule sees; `ns_load` per load).

Tool notes: `stream` times each repetition from the earliest thread start
to the latest thread end (the first version timed thread 0 only and could
report impossible multi-thread "best" values) and is built with `-O3`
without `-mcpu=native`, which matches the OpenMP reference STREAM on M1
(the first version, `-O2 -mcpu=native`, reached only ~48 GB/s copy on one
P core). `matvec` uses NEON FMLAL (f16 products into f32) and streams at
memory speed (the first version, scalar conversions, was compute-bound at
~10 GB/s). Every run also saves the CPU energy model (`<workload>.em`).

## Cycling policies by hand

All switches are runtime parameters; no restart:

```
P=/sys/module/apple_cpu_memvote/parameters
echo cpufreq > $P/mode        # off | auto (default) | force | cpufreq | task
echo 1 > $P/hint              # hints, in any mode
echo +/membound.slice > $P/hint_cgroups
echo 1234 > $P/hint_pid       # or: ./memvote-hint -- ./workloads/stream -t 1 -d 30
echo 1 > $P/em; echo live > $P/em_model
echo 60:64000000,75:128000000,90:200000000 > $P/freq_map
cat /sys/bus/platform/drivers/apple-cpu-memvote/*/vote_stats
echo 1 > /sys/bus/platform/drivers/apple-cpu-memvote/*/vote_stats_reset
```

## What to record and compare

Per policy and workload (`summarize.py` columns):

- bandwidth: `stream*`, `matvec*` GB/s; `bursts` `first_ms_GBs` against
  `burst_GBs` (how much of a burst runs before the request is in place);
  `migrate` per-cluster `first` against `stay`;
- power `W`: `idle` (must equal `auto`/`off`: no idle cost),
  `sha256x10` (must stay at `off`'s level: a request under compute-bound
  load costs 0.8-2.3 W by level; `force` shows the cost), and under memory
  load;
- the vote: `writes_s` (dashboard writes per second, summed over
  clusters), `voted_pct` (cluster-time with a request), `kicks_s`,
  `worker_s` (engine wake-ups), `ticks_s` (PMU overflow interrupts),
  `switches_s`;
- overhead: `pipe` usecs/op per policy (task and hints add a probe to
  every context switch; auto, cpufreq and off must equal each other);
- energy model (`auto+em`, `task+em-live`): `em_updates`, and whether
  `sha256x10`/`matvec` placement or power changes; also
  `/sys/kernel/debug/energy_model/cpu*/ps:*/power` while `em=1`.

## What to watch for

- With mode=auto (the default; `auto-0034` for the E hold of 0034) everything must match the 7.3.4 plus
  kernels without these patches (docs/pmp-fabric-dram-requests.md):
  STREAM 10 threads ~160/165 GB/s, one P thread ~76/82, idle and sha256
  power equal to `off`.
- cpufreq/task: votes that never drop (`voted_pct` near 100 on `idle` or
  `sha256x10`), votes that flap (`writes_s` far above 2 x 1000/hold_ms per
  cluster), or that never come (`stream1` at `off`'s ~25 GB/s).
- task: `migrate` `first` should be at `stay`'s level on every cluster;
  check `bursts` too (a task whose average is high votes at switch-in).
- hints: `hint-only` must give `stream1` full bandwidth while `sha256x10`
  (not hinted) stays at `off`'s power.
- The E cluster (0058): the PMP applies a request only while its cluster
  is powered, so a held P request is free at idle but a held E request
  costs ~0.5 W. Compare `auto` (E hold 10 ms, the default) with `auto-0034` (100 ms): the E
  cluster's `ms_voted` (`little 1` in `vote_stats`) in the engine modes;
  `stream1e` must still get its bandwidth (the E request comes after
  `e_delay_us`, 2 ms).
- Fabric and DRAM clocks are shared: a P cluster's request also lifts an
  awake E cluster, so read `stream1e` with that in mind.
- Kernel log: warnings, "request of ... failed", PMP crashes, hangs. The
  engine's kthread is `apple-memvote` (SCHED_FIFO): it should be nearly
  idle (`worker_s` a few per second at most when nothing changes).
- Suspend/resume and CPU hotplug: not exercised on hardware yet (the
  platform refuses CPU offlining; see docs).

## Parameters

All can be changed between runs without a rebuild. From the measured PMP
behaviour (0058; docs/pmp-memdemand.md, "Measured PMP behaviour"):
`min_interval_us` 2000 (the PMP follows changes down to ~1 ms and needs
~0.8 ms to full bandwidth), `e_hold_ms` 10 and `e_delay_us` 2000 (E
cluster), `em_power` 800/1610/2280 mW (compute-bound cost of 7/7, 11/7,
11/9). Still chosen rather than measured: `hold_ms` (100), `tick_kcyc`
(3000 thousand cycles, ~1 ms), `task_tau_kcyc` (6000), `freq_map`, and
from the first hardware test's findings `confirm_ticks` (3) and
`probe_hold_ms` (5) for cpufreq, `task_min_kcyc` (1000) for task.
