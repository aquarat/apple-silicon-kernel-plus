# PMP vote policies: cpufreq-coupled and per-task requests

| | |
|---|---|
| patches | `0054-soc-apple-cpu-memvote-Add-an-event-driven-engine-and.patch`, `0055-soc-apple-cpu-memvote-Add-mode-task-following-each-t.patch`; core hooks 0050-0053 ([pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md)); hints 0056 ([pmp-memdemand-hints.md](pmp-memdemand-hints.md)); energy model 0057 ([pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md)); measured timing, E-cluster handling and power, `0058-soc-apple-cpu-memvote-Use-the-measured-PMP-timing-le.patch` ([below](#measured-pmp-behaviour-0058)) |
| config | none new: `APPLE_CPU_MEMVOTE=m` selects the hidden `SCHED_MEM_DEMAND` |
| builds on | 0030-0034 ([pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md)), 0045-0049 ([pmp-t6002-t8112.md](pmp-t6002-t8112.md)) |
| default | `mode=auto`, `hint=0`, `em=0` (the engine is not armed); new: `auto_e_hold=1`, so `mode=auto` drops an E-cluster request after 10 ms instead of 100 ([Decisions](#decisions-2026-12-03)) |
| tests | [tests/pmp-memdemand/](../tests/pmp-memdemand/README.md) |
| later | 0059 adds a latency rule and a burst rule to `mode=auto`, on by default ([pmp-memvote-bursts-latency.md](pmp-memvote-bursts-latency.md)) |
| status | two hardware test rounds on an M1 Max ([Testing](#testing)). `auto` (default) and hints: ready. `cpufreq`: works, not better than `auto`. `task`: **experimental** (costs ~3 % per context switch). `em=1`: no measurable effect |

## What it does

`apple-cpu-memvote` (0034) asks the PMP for fabric and DRAM bandwidth for
each CPU cluster while it is memory-bound. Its policy, `mode=auto`, samples
every CPU from a work item every 10 ms and keeps a request 100 ms after the
last memory-bound sample. These patches add an event-driven engine to the
same module and four more policies, all switchable at run time:

| policy | switch | decided | patch | status (hardware tests) |
|---|---|---|---|---|
| sampled (today's) | `mode=auto` (default) | every 10 ms, work item | 0034 (+ E hold, 0058) | the default; passes every check; misses 5 ms bursts |
| cpufreq-coupled | `mode=cpufreq` | at each frequency change, and every ~1 ms of a CPU's busy time | 0054 | works; not better than `auto` (+0.7 W under compute-bound load) |
| per-task demand | `mode=task` | at each context switch (and ~1 ms tick), from the incoming task's history | 0055 | **experimental**: +3 % per context switch, no burst advantage left |
| user-space hints | `hint=1`, any mode | at each context switch, from a task or cgroup mark | 0056 | works as designed |
| energy model | `em=1`, any mode | fabric/DRAM power of the requests added to the CPU energy model | 0057 | no measurable effect |

`mode=off` and `mode=force` stay for A/B measurements.

### Measured PMP behaviour (0058)

Measured on an M1 Max (t6001, a 14"/16" MacBook Pro with the PMP running)
with a lab module that writes the CPU clusters' slots and polls the PMGR
fabric and DRAM-controller state registers and the PMP's DVFS state, plus
single-thread streaming at 10 us resolution and SMC system power:

- **Tick:** the PMP reads the slots on a ~228 us tick. From the completion
  of a write, the first state change comes after 146-377 us (evenly
  spread). On a raise the fabric reaches its level ~300 us after the write
  (median) and the DRAM controller ~620 us (~470 us if it changed within
  the last ~20 ms); single-thread bandwidth reaches 50 % of its gain after
  ~0.33 ms and 90 % after ~0.8 ms (p99 0.92 ms). A release takes effect
  after ~0.6 ms. The PMP has no hysteresis.
- **Granularity:** it follows changes down to ~1 ms apart. At 0.5 ms the
  release never completes; faster, it samples the slot at random phases,
  and the DRAM controller is in transition 15-49 % of the time; each DRAM
  controller switch briefly cuts bandwidth. Hence `min_interval_us` = 2000
  (0058; was 1000): every level is held for more than twice its time to full
  bandwidth, the transition time at the limit is halved, and a request
  still rises within 2 ms of a drop, which can only happen `hold_ms` after
  the demand ended. Votes per context switch would be pointless and
  harmful; the engine never does that.
- **Cost of a write:** 0.3-0.5 us back to back, ~0.9-1.1 us isolated
  (non-posted store), reads 0.3-0.7 us.
- **Gating by cluster power:** the PMP applies a cluster's request only
  while that cluster is out of cluster power-down; it re-applies it
  135-364 us after the cluster wakes. The fabric and DRAM clocks are shared:
  any awake cluster's request gives every cluster the bandwidth. (0034's
  reading that "each cluster needs its own vote" was this gating: the other
  cluster was asleep.) So a held P-cluster request costs nothing measurable
  at idle (+0.11 / +0.03 W), and Linux need not withdraw it when the cluster
  idles; but the E cluster wakes for housekeeping so often that a held E
  request costs **+0.47 W** at idle.
- **Levels:** of a request word, only FAB0 (0, 1, >= 2: fabric 3, 7, 11)
  and DCS (<= 2, >= 3: DRAM controller 7, 9; 9 forces fabric >= 7) have a
  visible effect; FAB1-3 and SOC do nothing from a CPU slot; slots combine
  as a per-field maximum. The provider's steps (0033) reach 7/7, 11/7 and
  11/9, which the policies use through `bw_kbps`, `freq_map` and
  `hint_kbps`; nothing relies on the inert fields.

| state (fabric / DRAM ctrl) | 1 thread copy GB/s | 10 threads triad GB/s | idle W | sha256 x10 W | STREAM 10 threads W | J/GB (system) |
|---|---|---|---|---|---|---|
| 3 / 7 (no request) | 25 | 67 | | | | 0.287 |
| 7 / 7 (up to 64 GB/s) | 70 | 127 | +0.17 | +0.80 | +3.65 | 0.181 |
| 11 / 7 (up to 128 GB/s) | 80 | 136 | +0.36 | +1.61 | +4.81 | 0.178 |
| 7 / 9 (DCS only; = PMP not running) | 52 | 135 | +0.29 | +1.50 | +5.96 | 0.186 |
| 11 / 9 (above 128 GB/s; the default request) | 76 | 161 | +0.50 | +2.28 | +7.72 | 0.168 |

Power deltas are against no request in the same round, with all three
CPU slots asking. For memory-bound work 11/9 has the lowest energy per
byte, so `bw_kbps` and `hint_kbps` stay at 200 GB/s; a graded `freq_map`
saves power only where the cluster cannot use the bandwidth. For
compute-bound work every raised level is pure cost, which is why requests
must follow memory demand.

**Efficiency clusters (0058).** For clusters with less CPU capacity than
the biggest one (the E cluster; two on t6002):
- the engine's sources drop the request `e_hold_ms` (10) after it stopped
  being wanted, instead of `hold_ms` (100): about when the PMP drops a
  P cluster's request after it idles (6-11 ms median), so an E request does
  not stay applied across the next housekeeping wakes;
- `mode=cpufreq` and `mode=task` raise it only after it has been wanted for
  `e_delay_us` (2000): a shorter housekeeping burst would gain at most ~1 ms
  of bandwidth (the raise itself takes ~0.8 ms) for a request each later
  wake re-applies;
- hints rise at once (the owner's word) but use the short hold;
- `mode=auto` uses `e_hold_ms` for them too (`auto_e_hold`, default 1; 0
  gives back 0034's `hold_ms` for every cluster). Measured (second
  hardware round): the E cluster's request time under `auto` fell from 86
  to 23 % with a memory-bound thread moving between clusters, and from 63
  to 15 % with a mat-vec on all CPUs, with unchanged bandwidth (migrate
  first period E/P0/P1 32/57/62 GB/s, one E thread 34 GB/s). P clusters
  keep `hold_ms`.

`vote_stats` marks these clusters (`little 1`).

### mode=cpufreq (policy 1)

Works, but is not better than `auto` (second hardware round): no idle cost,
full bandwidth for memory-bound work, +0.7 W over `off` under compute-bound
sha256 on 10 threads (P clusters holding a request 3-4 % of the time, ~10
short probe requests a second per P cluster) where `auto` costs +0.35 W, and
5 ms bursts at `auto`'s level (22.1 against 20.2 GB/s). Use `auto`.

- Each CPU gets a cycle counter (`CORE_ACTIVE_CYCLE`) whose overflow every
  `tick_kcyc` thousand cycles (3000: ~0.9 ms at 3.2 GHz, ~1.5 ms on an E
  core) is the engine's "tick". It counts only while the CPU runs, so an
  idle CPU gets no interrupts.
- At each tick the CPU reads its L1D load-miss counter and judges the
  interval with the sampled policy's rules: at least `mpkc` (10) misses
  per 1000 cycles, busy for `busy_pct` (50 %) of the time since the last
  tick at the cluster's frequency. Entering idle (`cpu_idle` tracepoint)
  ends a CPU's memory-bound state.
- A cluster with `min_cpus` (1) memory-bound CPUs asks for bandwidth by its
  frequency, read from the `cpu_frequency` tracepoint, i.e. at the moment
  schedutil (or any governor) sets it, as a percentage of the scheduler's
  reference frequency (`arch_scale_freq_ref()`, which 0043 makes the table
  maximum including boost): `freq_pct` (60) and `bw_kbps` (200 GB/s) as in
  the sampled policy, or a table, `freq_map=pct:kbps,...`, so a slower
  cluster asks for a lower fabric/DRAM step (memlat style). The frequency
  only grades the request: without a memory-bound CPU there is none.
- **Probe and confirm.** One memory-bound tick raises the request at once,
  but keeps it only `probe_hold_ms` (5) after the demand ends; once a CPU of
  the cluster has been memory-bound for `confirm_ticks` (3) ticks in a row,
  the request is kept `hold_ms` (100) after the last such tick. Why: in the
  first hardware test (below) single ~1 ms windows over the threshold under
  compute-bound load (sha256 on 10 threads), about 1.3 a second per
  cluster, each held for 100 ms, kept the P clusters' requests up 40-60 %
  of the time (+2.85 W). A shorter hold alone (30 ms) cut that to ~+1 W but
  let a request lapse while a memory-bound thread was on another cluster
  (migrate: 47 against 64 GB/s in the first 2 ms back). Probe-then-confirm
  keeps the quick rise and holds long only for sustained demand.
- No change to `apple-soc-cpufreq.c`: the exported `cpu_frequency`
  tracepoint is called from `cpufreq_driver_fast_switch()` and from the slow
  path, so the frequency decision is seen without a driver hook (and without
  touching 0042's file).

### mode=task (policy 2, experimental)

**Experimental.** Measured in the second hardware round: it no longer holds
requests at idle or under compute-bound load, but it adds ~3 % to a
context switch (one-CPU pipe ping-pong: 1.57 against 1.52-1.53 us per round
trip), and it gives no bandwidth advantage over `auto` any more (5 ms
bursts: 22.4 GB/s against `auto`'s 20.2; the first round's 26.7 came from
requests that never dropped), while the E cluster loses its first period
after a migration (28.6 against 33.8 GB/s). Do not use it in production;
reducing the switch cost and getting bursts right are open work.

- The same counters are read when a task is switched out (`sched_switch`,
  exported by 0050; not when the CPU comes out of idle) and at each tick;
  what was counted is charged to the task that ran, as a decaying average
  of its misses per 1000 cycles in `task_struct::mem_demand` (0051).
- **Only sustained stints count as demand.** A stint (switch-in or tick to
  switch-out or tick) of at least `task_min_kcyc` (1000) thousand cycles is a
  sample of what it measured, less the misses of refilling a cold L1D
  (4096) if it began at a switch-in; a shorter stint is a sample of zero.
  The average moves towards each sample by dc / 2^shift, 2^shift the power
  of two at or below `task_tau_kcyc` (6000) thousand cycles, at least one
  unit down per stint, so tasks that only wake briefly decay to zero; it
  does not decay while the task sleeps. A new task (no CPU time yet) starts
  at zero instead of its parent's value. Why: in the first hardware test,
  every miss counted as demand, and a short stint is mostly a cold cache
  being refilled: short-lived wake-ups (and, through fork, the processes
  they started, such as the test kit's own 10 Hz power sampler) looked
  memory-bound, and the P clusters held requests 82-93 % of the time at
  idle (+0.5-0.7 W) and 99.5 % under compute-bound load (+3 W).
- A CPU is memory-bound while it runs a task whose average is at or above
  `mpkc`, from the moment that task is switched in. The request follows the
  task to whichever cluster it runs on, and is asked for as soon as a known
  memory-bound task comes back.
- The cluster's request then follows its frequency and `min_cpus` as in
  `mode=cpufreq`. Queued tasks do not count (that would need enqueue hooks);
  a queued task asks when it is switched in, within a scheduler slice.

### The engine (0054)

- Every source has its own interconnect path per cluster (fast: the
  cpufreq or task policy; hint), beside the sampled policy's; the provider
  aggregates (largest request) and writes the PMP slot only when the
  request word changes. The sampled policy's code path is unchanged; in
  `cpufreq` and `task` modes it withdraws its own request and idles at 1 Hz.
- Atomic paths (tick interrupt, `sched_switch` with the runqueue lock held,
  tracepoints) only set what a source wants for a cluster (an atomic) and,
  if that is more than it has, queue an `irq_work`; the irq_work moves a
  `kthread_delayed_work` forward on the engine's kthread worker
  (`apple-memvote`, SCHED_FIFO low, freezable). The kthread calls
  `icc_set_bw()`, which sleeps (the interconnect core's mutex; the request
  layer then writes the dashboard with non-posted stores under a spinlock,
  0031). Nothing writes MMIO from a context switch or an interrupt.
- A higher request goes out at once, or `min_interval_us` (2000) after the
  source's previous change; a lower one when the source has wanted less for
  `hold_ms` (100, shared with the sampled policy). While a request is held
  the kthread looks again every `hold_ms`; the atomic side never kicks it
  for a lower request.
- A maintenance work (system freezable workqueue) arms what the settings ask
  for, on any setting change and then every second while needed: it creates
  the perf counters, registers the tracepoint probes and enables static keys;
  and takes them down when the setting changes or the PMP stops running
  (then the requests are withdrawn at once). With the defaults nothing is
  armed and the maintenance work does not run.
- Concurrency: a cluster's wanted bandwidth is computed and stored under a
  per-cluster raw spinlock (several CPUs and the frequency probe update the
  same cluster); the atomic side's store and the kthread's are ordered by
  full barriers, so a rise is never lost between them (the kthread looks
  again if the source changed while it wrote).
- CPU hotplug: a CPU going offline leaves its memory-bound and hinted
  state and counts as nothing until it is back (a late tick cannot count
  it again); its counters (perf drops a CPU's events when it goes offline)
  are released after an RCU grace period and created again once it is
  online, as 0034 does for its own. Disarming resets the counts under the
  hotplug lock.
- System sleep: the kthread and the maintenance work are frozen before
  devices suspend; the report driver withdraws all requests at suspend and
  restores them at resume (0031). At removal and shutdown everything is
  disarmed and the engine's requests are withdrawn.
- No provider (t8112: no step table; t8103; machines without the report
  node): the memvote device is never registered, so nothing here runs. PMP
  not running: nothing is armed (the settings are kept and re-checked every
  second).

### Statistics

`/sys/bus/platform/drivers/apple-cpu-memvote/*/vote_stats` (0034's `stats`
is unchanged):

```
cluster1 cpus 2-5 khz 3228000 ref_khz 3228000 nbound 1 nhinted 0 kbps 200000000 slot_writes 4 ms_voted 2950 auto_kbps 0 little 0
cluster1 fast want 200000000 kbps 200000000 changes 4 ups 2 ms_held 2950
cluster1 hint want 0 kbps 0 changes 0 ups 0 ms_held 0
engine mode 4 armed 0x2 wanted 0x2 pmp 1 ms 3010 ticks 9120 switches 25411 kicks 2 worker_runs 37 em_updates 0
```

Per cluster: frequency, the scheduler's reference frequency, memory-bound
and hinted CPUs, the request in place (largest of all policies), its
changes (`slot_writes`, at most one dashboard write each) and time held;
per source: wanted and applied bandwidth, changes, rises, time held; for the
engine: mode, armed and wanted features (bit 0 cpufreq, 1 task, 2 hint, 3
em), PMP running, time since reset, ticks, context switches seen, irq_work
kicks, kthread runs, energy-model updates. Writing anything to
`vote_stats_reset` zeroes the counters. Rates (writes/s and so on) are
counts over `ms`.

### Parameters

All under `/sys/module/apple_cpu_memvote/parameters/`, writable at run time:

| parameter | default | used by | meaning |
|---|---|---|---|
| `mode` | `auto` | all | `off`, `auto`, `force`, `cpufreq`, `task` |
| `hold_ms`, `mpkc`, `busy_pct`, `freq_pct`, `min_cpus`, `bw_kbps` | 100, 10, 50, 60, 1, 200000000 | auto, cpufreq, task (busy_pct: auto, cpufreq) | 0034's thresholds, shared |
| `period_ms` | 10 | auto | 0034's sampling period |
| `tick_kcyc` | 3000 | cpufreq, task | thousand cycles per tick |
| `min_interval_us` | 2000 (0058; 1000 before) | cpufreq, task, hints | shortest time between two changes of a cluster's request per source |
| `e_hold_ms` | 10 (0058) | all engine policies; auto unless `auto_e_hold=0` | `hold_ms` of efficiency clusters |
| `e_delay_us` | 2000 (0058) | cpufreq, task | an efficiency cluster asks only after wanting bandwidth this long |
| `auto_e_hold` | 1 (0058) | auto | `mode=auto` uses `e_hold_ms` for efficiency clusters; 0: 0034's `hold_ms` everywhere |
| `task_tau_kcyc` | 6000 | task | averaging length of a task's intensity (rounded down to a power of two cycles) |
| `task_min_kcyc` | 1000 | task | shorter stints count as no demand |
| `confirm_ticks` | 3 | cpufreq | memory-bound ticks in a row before a request is held `hold_ms` |
| `probe_hold_ms` | 5 | cpufreq | hold of a request not (yet) confirmed |
| `freq_map` | empty | cpufreq, task | `pct:kbps,...`; empty: `freq_pct`/`bw_kbps` |
| `hint`, `hint_kbps`, `hint_cgroups`, `hint_pid` | 0, 200000000 | hints | [pmp-memdemand-hints.md](pmp-memdemand-hints.md) |
| `em`, `em_model`, `em_power`, `em_interval_ms` | 0, static | energy model | [pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md) |

`min_interval_us`, `e_hold_ms` and `e_delay_us` follow from the measured
PMP timing (0058, above). `hold_ms`, `tick_kcyc`, `task_tau_kcyc` and
`freq_map` are still chosen, not measured: with P-cluster requests free at
idle (the PMP drops them when the cluster sleeps), `hold_ms` mainly decides
how long a request outlives memory-bound phases under compute load.

## Why

The sampled policy works (STREAM 160/165 GB/s, no idle or compute cost),
but it reacts in 10-20 ms and only after it has seen a cluster be
memory-bound: short bursts and threads that move between clusters run
part of their time at the PMP's lowest levels (about a third of the
bandwidth), and every 10 ms it wakes a CPU to look. A request tied to
the frequency decision is the usual pattern on other SoCs (Qualcomm's
memlat, MediaTek's DVFSRC with CPU OPP bandwidth), and a per-task
intensity lets the request move with the task. Holding a request all the
time is not an option: under compute-bound load on an M1 Max it costs
0.8-2.3 W by level (0058's measurements), and an E-cluster request held at
idle 0.47 W.

## Design choices and alternatives

- **One module, separate requests.** The new policies live in the same
  module as 0034, behind its `mode` switch, but use their own interconnect
  paths, so 0034's code path and its numbers stay as they are, and the
  provider's per-node aggregation combines a policy with the hints.
- **Counter overflow as the tick.** The scheduler tick has no exported
  hook, and a module hrtimer would wake idle CPUs; a cycle-counter overflow
  fires only while the CPU runs and costs one PMU interrupt per ~1 ms of
  busy time. It uses two more pinned counters per CPU (of ten) while armed.
- **Tracepoints over driver hooks.** `cpu_frequency` and `cpu_idle` are
  already exported; `cpufreq` transition notifiers cannot be used with
  fast switching (registering one disables it). `sched_switch` needed an
  export (0050).
- **irq_work then a kthread.** The atomic contexts cannot sleep and
  `sched_switch` cannot wake a task (runqueue lock held), so the irq_work is
  the way out; `icc_set_bw()` sleeps. A SCHED_FIFO kthread is not delayed
  by the memory-bound CFS task it votes for.
- **Per-task state in task_struct** (0051) rather than a table in the
  driver: no lookup per switch, no exit hook. Fork copies it: the hint is
  inherited on purpose; the average is reset by the driver when the new
  task first runs.

## Overhead (expected; to be measured)

- Defaults: none. No probe, counter, static key or work runs; the module
  is 0034 plus an idle kthread.
- A dashboard write costs 0.3-1.1 us (measured); with `min_interval_us`
  there are at most 500 per second per cluster and source.
- `mode=cpufreq`: one PMU interrupt per ~1 ms of busy CPU time per CPU,
  a probe on `cpu_idle` (a few atomics at idle entry) and on
  `cpu_frequency`; kthread wake-ups only on rises and every `hold_ms` while
  a request is held.
- `mode=task`: the above (without `cpu_idle`) plus, per context switch, two
  local counter reads (none when the CPU comes out of idle), a shift and a
  few stores; a division only after a long stint. The first version (two
  divisions and a call per switch) added 4 % to a one-CPU pipe ping-pong
  (1.59 against 1.53 us per round trip); the current one still adds ~3 %
  (1.57 against 1.52-1.53 us).
- `hint=1`: per context switch a byte test, and an ancestor test per
  registered cgroup while cgroups are registered.

## Testing

Build: on the 7.3.4 tree with every patch before them (0001-0049,
`plus8`), each patch builds with W=1 without warnings, the kernel and the
module build in the project's build container, the module links against
the exports of 0050-0053 (modpost), and `checkpatch --strict` reports only
"does MAINTAINERS need updating" for the new files (as for 0034). An independent code review
of the series found a stack overflow in the `hint_cgroups` parser, a lost
wake-up of the kthread, racing updates of a cluster's request, hotplug
miscounts and sticky cpufreq inefficiency marks from the energy model; all
are fixed in these patches.

**First hardware test** (M1 Max 16", PMP running, 0050-0057 as first
written, without 0058; the test kit, 13 policies x 10 workloads x 2 rounds,
20 s each; SMC power, 10 Hz):

| policy | idle W | sha256 x10 W | STREAM 10 threads (mean copy/triad) | 5 ms bursts GB/s | migrate first / stay (P0) | pipe us |
|---|---|---|---|---|---|---|
| off | 4.88 | 33.90 | 54 / 68 | 20.3 | 26 / 25 | 1.53 |
| auto (default) | 4.70 | 34.13 | 171 / 173 | 20.2 | 60 / 57 | 1.53 |
| force | 5.80 | 36.69 | 172 / 178 | 25.2 | 65 / 64 | 1.52 |
| cpufreq | 4.97 | **36.75** | 171 / 176 | 22.2 | 63 / 64 | 1.53 |
| task | **5.40** | **36.90** | 172 / 175 | 26.7 | 67 / 67 | **1.59** |
| hint-only | 4.97 | 34.69 (not hinted) | 172 / 176 (hinted) | 25.3 | 66 / 65 | 1.54 |

- `auto` passed every check (full bandwidth, no idle or compute cost, no
  context-switch cost, engine unarmed); its gap is short bursts (off's
  bandwidth).
- `cpufreq` held P-cluster requests 40-60 % of the time under compute-bound
  sha256 (+2.85 W): fixed by probe-then-confirm (above).
- `task` held requests at idle and under compute load and cost 4 % per
  context switch: fixed by counting only sustained stints, starting new
  tasks at zero and a cheaper switch path (above).
- Hints worked as designed. `em=1` updated the energy model (counted) but
  changed nothing visible: those workloads were pinned or used every CPU,
  where EAS makes no choice ([pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md)).
- The first round's kit had two measurement errors, fixed for the second:
  its `stream` capped one thread at ~48/68 GB/s, and its `matvec` was
  compute-bound (~10 GB/s).

**Second hardware test** (same machine and conditions; 0050-0058 with the
fixes above, `auto_e_hold` still 0 by default and run as its own row; the
fixed kit, 11 policies x 11 workloads x 2 rounds, 20 s each). Power
deltas are against `off` in the same round:

| check | first round | second round | verdict |
|---|---|---|---|
| `auto`: idle W, `auto` / `off` | 4.70 / 4.88 | 5.12 / 5.15 | no idle cost |
| `auto`: sha256 x10, request time / W over `off` | 0 % / +0.2 | 0.1-0.2 % / +0.35 | no compute cost |
| `auto`: 5 ms bursts, GB/s (`off`) | 20.2 (20.3) | 20.2 (20.5) | misses short bursts |
| `auto` + `auto_e_hold=1`: E request time, migrate / mat-vec | (not run) | 86 -> 23 % / 63 -> 15 %, same bandwidth | adopted as the default |
| `cpufreq`: sha256 x10, P0/P1 request time | 59 / 40 % | 4.2 / 3.1 % | fixed |
| `cpufreq`: sha256 x10, W over `off` | +2.85 | +0.7 (~10 probe writes/s per P cluster) | works, costs more than `auto` |
| `cpufreq`: idle request time / W | 1.1 / 0.5 % / +0.1 | 0.4 / 0.1 % / +0.0 | no idle cost |
| `cpufreq`: migrate first / stay, E/P0/P1 | 32/63/62 / 34/64/64 | 29/60/58 / 33/64/63 | slightly slower first period |
| `cpufreq`: 5 ms bursts, GB/s | 22.2 | 22.1 | close to `auto` |
| `task`: idle request time E/P0/P1 | 12 / 82 / 93 % | 0 / 4.9 / 2.2 % (+0.14 W) | fixed |
| `task`: sha256 x10 request time E/P0/P1 | 63 / 99.5 / 99.7 % | 0 / 4.7 / 1.2 % (+0.6 W) | fixed |
| `task`: pipe, us per round trip (`auto` 1.53, `off` 1.52) | 1.59 | 1.57 | **+3 % per context switch** |
| `task`: migrate first / stay, P0 and P1 | 66.7 / 66.5 | 64.6 / 64.1, 63.9 / 63.9 | first period = stay |
| `task`: migrate first / stay, E | 33.7 / 34.3 | 28.6 / 33.8 | **regression** |
| `task`: 5 ms bursts, GB/s | 26.7 | 22.4 | **advantage gone** |
| `em=1`: unpinned bursts on the E cluster (`e_share`) | (no workload) | `auto` 0.99, `auto+em` 0.98, `task` 0.99, `task+em-live` 0.98 | **no effect** |
| hints | pass | bursts 24.9-25.3, migrate first = stay, un-hinted sha256: no request | pass |
| one E-core thread (`stream1e`), GB/s | 20 -> 25 | 20.6 -> 34.1 (new kit) | a request works on E |
| mat-vec, all CPUs, GB/s | (kit compute-bound) | 106 with any request, 45 without | every voting policy gets it |

No kernel message during the 2 h 15 min run. The hardware test plan is
[tests/pmp-memdemand/README.md](../tests/pmp-memdemand/README.md).

## Decisions (2026-12-03)

From the second hardware round:
- **`mode=auto` stays the default**: it passes every check; its one gap is
  short bursts (5 ms every 55 ms get `off`'s bandwidth).
- **`auto_e_hold` defaults to 1** (0058): `mode=auto` drops an E-cluster
  request after `e_hold_ms` (10) instead of `hold_ms` (100). It cut the E
  cluster's request time from 86 to 23 % and from 63 to 15 % without losing
  bandwidth, and a held E request costs ~0.5 W at idle.
- **`mode=cpufreq` is documented as working**, not as better than `auto`:
  +0.7 W under compute-bound load where `auto` costs +0.35 W, and no burst
  or migration gain.
- **`mode=task` is experimental**: ~3 % on every context switch while
  armed, and no bandwidth advantage left.
- **Hints are ready** for known memory-bound jobs (opt-in).
- **`em=1` showed no measurable effect** (unpinned bursts stayed on the E
  cluster 98-99 % of the time with or without it); it stays in, off by
  default, with no claimed benefit.

## Limitations and open items

- Next steps (not done here): reduce `mode=task`'s context-switch cost
  (e.g. read the counters only for tasks that can matter, or attribute per
  tick only), and get its burst response back without the false holds the
  first version had (e.g. a cold-cache estimate per task instead of a fixed
  stint length); find why the E cluster's first period after a migration
  is slower under `task` and `cpufreq` (`e_delay_us`, `e_hold_ms`); cut
  `cpufreq`'s unconfirmed probe writes under compute load; decide whether
  `em=1` should stay.
- The PMP's timing, levels and power were measured on one M1 Max (t6001,
  one PMP firmware); M1 Pro and M1 Ultra may differ. `hold_ms`,
  `tick_kcyc`, `task_tau_kcyc` and `freq_map` remain choices within the
  sampled policy's known-good range.
- The energy model charges each asking cluster the full cost of a state
  that all clusters share; with several clusters asking it over-counts.
- Only running tasks count in `mode=task`.
- The memory measure is 0034's L1D load misses per 1000 cycles, which
  L2-resident working sets also trigger.
- CPU hotplug and suspend/resume paths are compile-tested only (the
  platform refuses CPU offlining; `pm_test` hangs the test machine without
  these patches too).
- t6002 is handled like t6000/t6001 (six clusters from 0047), untested.

## Hardware

M1 Pro/Max (t6000, t6001) with the PMP running; t6002 by the same code,
untested. Elsewhere nothing changes (no provider, no device).

## Upstream status and provenance

Not submitted. This project's work. The core hooks (0050-0053) are small
exports and one task_struct field; the driver is `GPL-2.0-only OR MIT`
like 0034. No Apple code or data: the counters are Asahi's
`apple_m1_cpu_pmu` events, the requests go through 0031-0033.
