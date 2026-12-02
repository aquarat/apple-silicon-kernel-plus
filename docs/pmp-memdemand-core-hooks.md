# Core hooks for the PMP vote policies

| | |
|---|---|
| patches | `0050-sched-Export-the-sched_switch-tracepoint-to-modules.patch`, `0051-sched-Add-per-task-memory-demand-state-for-bandwidth.patch`, `0052-perf-core-Export-perf_event_read_local.patch`, `0053-PM-EM-Export-the-runtime-table-helpers.patch` |
| used by | 0054-0057, `apple-cpu-memvote` ([pmp-memdemand.md](pmp-memdemand.md)) |
| config | `SCHED_MEM_DEMAND` (hidden bool, selected by `APPLE_CPU_MEMVOTE`) |
| status | compile-tested; no behaviour change by themselves |

The policies of [pmp-memdemand.md](pmp-memdemand.md) live in a module.
Four things they need are not available to modules in the 7.3.4 tree; each
is its own small patch, so each can be judged, dropped or replaced alone.
What was checked first: the scheduler exports its bare tracepoints
(`pelt_*_tp`, `sched_*_tp`, none per task switch), power-traces.c exports
`cpu_idle` and `cpu_frequency` (used as they are), and the energy model
exports `em_dev_update_perf_domain()` but not its helpers.

## 0050 sched: export `sched_switch`

- **What:** `EXPORT_TRACEPOINT_SYMBOL_GPL(sched_switch)` in
  `kernel/sched/core.c`.
- **Why:** `mode=task` charges PMU counts to the task that ran and asks for
  the task being switched in; hints (0056) are per task. Nothing else tells
  a module which task a CPU runs and when that changes; preempt notifiers
  are per task and registered by the task itself.
- **Cost:** none while no probe is registered (a static key in the
  tracepoint). The probe runs in `__schedule()` with the runqueue lock held
  and interrupts off: it must not sleep or wake tasks, so the driver only
  updates atomics and queues an irq_work.
- **Alternatives:** finding the tracepoint by name
  (`for_each_kernel_tracepoint()`), as out-of-tree tracers do, needs no
  core change; not used, since an in-tree driver should use an exported
  tracepoint and the export makes the dependency visible. Upstream would
  more likely want a new bare hook (`DECLARE_TRACE`, like `sched_entry_tp`)
  than an exported trace event; that is a slightly larger change with the
  same use here.

## 0051 sched: `task_struct::mem_demand`

- **What:** `struct sched_mem_demand { u16 avg; u8 hint; }` in
  `task_struct`, behind `SCHED_MEM_DEMAND`. The scheduler does not use it.
- **Why:** `mode=task` keeps each task's memory intensity between runs;
  hints mark tasks. Both must be read in the context switch (no lookup),
  follow the task's lifetime (no exit hook) and pass to children (fork
  copies `task_struct`; exec keeps it).
- **Layout:** with the Fedora arm64 configuration it fills part of the
  alignment hole before `sched_statistics` (pahole): `task_struct` does not
  grow.
- **Concurrency:** `avg` is written only on the CPU running the task (at
  its switch-out or tick); `hint` by the driver's parameter handler; they
  are separate fields, written with `WRITE_ONCE()`.
- **Alternatives:** a hash table in the driver keyed by task (a lookup per
  switch, stale entries without an exit hook); per-task perf events (far
  too heavy); BPF task storage (not for a kernel driver).

## 0052 perf: export `perf_event_read_local()`

- **What:** `EXPORT_SYMBOL_GPL(perf_event_read_local)`.
- **Why:** the driver reads its own CPU's counters in the context switch
  and in a counter-overflow handler. The exported `perf_event_read_value()`
  may send an IPI and takes a mutex. `perf_event_read_local()` is the
  existing interrupt- and NMI-safe local read that BPF uses from the same
  places.

## 0053 PM: EM: export the runtime table helpers

- **What:** `EXPORT_SYMBOL_GPL()` for `em_table_alloc()`,
  `em_table_free()` and `em_dev_compute_costs()`.
- **Why:** the runtime energy-model update
  (Documentation/power/energy-model.rst, "Runtime modifications") needs a
  new table, its costs and the release of the caller's reference;
  `em_dev_update_perf_domain()` alone is exported, so a module cannot use
  the documented procedure. 0057 adds the fabric/DRAM power of the requests
  to the CPU clusters' models.

## Upstream

Not submitted. 0050, 0052 and 0053 are exports of existing interfaces for
an in-tree module user; 0051 adds per-task state for one driver, which
upstream would more likely want as a generic "memory-bound" task attribute
(uclamp-like) if at all.
