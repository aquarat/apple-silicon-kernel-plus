# PMP vote policies: cpufreq-coupled and per-task requests

| | |
|---|---|
| patches | `0054-soc-apple-cpu-memvote-Add-an-event-driven-engine-and.patch`, `0055-soc-apple-cpu-memvote-Add-mode-task-following-each-t.patch`; core hooks 0050-0053 ([pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md)); hints 0056 ([pmp-memdemand-hints.md](pmp-memdemand-hints.md)); energy model 0057 ([pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md)) |
| config | none new: `APPLE_CPU_MEMVOTE=m` selects the hidden `SCHED_MEM_DEMAND` |
| builds on | 0030-0034 ([pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md)), 0045-0049 ([pmp-t6002-t8112.md](pmp-t6002-t8112.md)) |
| default | unchanged: `mode=auto`, `hint=0`, `em=0`; the engine is not armed |
| tests | [tests/pmp-memdemand/](../tests/pmp-memdemand/README.md) |
| status | compile-tested (W=1, checkpatch); **not yet run on hardware** |

## What it does

`apple-cpu-memvote` (0034) asks the PMP for fabric and DRAM bandwidth for
each CPU cluster while it is memory-bound. Its policy, `mode=auto`, samples
every CPU from a work item every 10 ms and keeps a request 100 ms after the
last memory-bound sample. These patches add an event-driven engine to the
same module and four more policies, all switchable at run time:

| policy | switch | decided | patch |
|---|---|---|---|
| sampled (today's) | `mode=auto` (default) | every 10 ms, work item | 0034 |
| cpufreq-coupled | `mode=cpufreq` | at each frequency change, and every ~1 ms of a CPU's busy time | 0054 |
| per-task demand | `mode=task` | at each context switch (and ~1 ms tick), from the incoming task's history | 0055 |
| user-space hints | `hint=1`, any mode | at each context switch, from a task or cgroup mark | 0056 |
| energy model | `em=1`, any mode | fabric/DRAM power of the requests added to the CPU energy model | 0057 |

`mode=off` and `mode=force` stay for A/B measurements.

### mode=cpufreq (policy 1)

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
  cluster asks for a lower fabric/DRAM step (memlat style).
- No change to `apple-soc-cpufreq.c`: the exported `cpu_frequency`
  tracepoint is called from `cpufreq_driver_fast_switch()` and from the slow
  path, so the frequency decision is seen without a driver hook (and without
  touching 0042's file).

### mode=task (policy 2)

- The same counters are read at every context switch (`sched_switch`,
  exported by 0050) and at each tick; what was counted is charged to the
  task that ran, as a decaying average of its misses per 1000 cycles in
  `task_struct::mem_demand` (0051): it moves by dc / (dc + tau), tau =
  `task_tau_kcyc` (6000) thousand cycles of the task's own CPU time, and does
  not decay while the task sleeps. Children start with their parent's value.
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
- A higher request goes out at once, or `min_interval_us` (1000) after the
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
cluster1 cpus 2-5 khz 3228000 ref_khz 3228000 nbound 1 nhinted 0 kbps 200000000 slot_writes 4 ms_voted 2950 auto_kbps 0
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
| `min_interval_us` | 1000 | cpufreq, task, hints | shortest time between two changes of a cluster's request per source |
| `task_tau_kcyc` | 6000 | task | averaging length of a task's intensity |
| `freq_map` | empty | cpufreq, task | `pct:kbps,...`; empty: `freq_pct`/`bw_kbps` |
| `hint`, `hint_kbps`, `hint_cgroups`, `hint_pid` | 0, 200000000 | hints | [pmp-memdemand-hints.md](pmp-memdemand-hints.md) |
| `em`, `em_model`, `em_power`, `em_interval_ms` | 0, static | energy model | [pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md) |

`min_interval_us`, `hold_ms`, `tick_kcyc` and `freq_map` are meant to be set
from the measured PMP reaction time (vote to fabric/DRAM state to
bandwidth) and the cost of a vote write, which are not measured yet.

## Why

The sampled policy works (STREAM 160/165 GB/s, no idle or compute cost),
but it reacts in 10-20 ms and only after it has seen a cluster be
memory-bound: short bursts and threads that move between clusters run
part of their time at the PMP's lowest levels (about a third of the
bandwidth), and every 10 ms it wakes a CPU to look. A request tied to
the frequency decision is the usual pattern on other SoCs (Qualcomm's
memlat, MediaTek's DVFSRC with CPU OPP bandwidth), and a per-task
intensity lets the request move with the task. Holding a request all the
time is not an option: it costs about 2.4 W under compute-bound load on an
M1 Max.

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
  driver: no lookup per switch, no exit hook, inheritance at fork.

## Overhead (expected; to be measured)

- Defaults: none. No probe, counter, static key or work runs; the module
  is 0034 plus an idle kthread.
- `mode=cpufreq`: one PMU interrupt per ~1 ms of busy CPU time per CPU,
  a probe on `cpu_idle` (a few atomics at idle entry) and on
  `cpu_frequency`; kthread wake-ups only on rises and every `hold_ms` while
  a request is held.
- `mode=task`: the above (without `cpu_idle`) plus, per context switch, two
  local counter reads, a 64-bit division and a few stores. To be measured
  with `perf bench sched pipe` (test kit `pipe`).
- `hint=1`: per context switch a byte test, and an ancestor test per
  registered cgroup while cgroups are registered.

## Testing

Compile-tested only, on the 7.3.4 `plus7` tree with 0045-0049: each patch
builds with W=1 without warnings, the module links against the exports of
0050-0053 (modpost), `checkpatch --strict` reports only "does MAINTAINERS
need updating" for the new files (as for 0034). An independent code review
of the series found a stack overflow in the `hint_cgroups` parser, a lost
wake-up of the kthread, racing updates of a cluster's request, hotplug
miscounts and sticky cpufreq inefficiency marks from the energy model; all
are fixed in these patches. The workloads of the test
kit were compiled and run briefly on an M1 Max without the PMP (no votes).
The hardware test plan is [tests/pmp-memdemand/README.md](../tests/pmp-memdemand/README.md).

## Limitations and open items

- Not run on hardware. Things to watch: requests that stay up on idle or
  compute-bound load, flapping (`slot_writes`), the cost per context switch
  in `mode=task`, the kthread's wake-up rate.
- The PMP's reaction time to a request and the cost of a write are not
  measured; `min_interval_us`, `hold_ms`, `tick_kcyc` and `freq_map`
  defaults are guesses within the sampled policy's known-good range.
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
