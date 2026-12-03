# PMP vote policies: user-space hints

| | |
|---|---|
| patch | `0056-soc-apple-cpu-memvote-Let-user-space-mark-tasks-and-.patch` |
| switch | `hint=1` (default 0), in any `mode` |
| parameters | `hint_kbps` (200000000), `hint_pid` (write-only), `hint_cgroups` |
| status | tested on an M1 Max in two rounds: works as designed (a hinted STREAM gets full bandwidth, 5 ms bursts 24.9-25.3 GB/s against 20.2 under `auto`, migrate first period = stay; un-hinted compute-bound work gets no request; ~0.01 us per context switch) |

## What it does

With `hint=1`, a cluster asks for `hint_kbps` while one of its CPUs runs a
task that user space marked memory-bound: from the moment the task is
switched in, without the PMU gates (the hint is the owner's word, like
uclamp), until `hold_ms` after the last such task stopped running there.
On an efficiency (E) cluster the request is dropped `e_hold_ms` (10) after
the last hinted task left (0058): the PMP re-applies a held request at
every wake of its cluster, and the E cluster wakes for housekeeping often
enough that a held E request costs ~0.5 W at idle.
It is its own request per cluster (the provider keeps the largest), so it
adds to whatever `mode` does; `mode=off hint=1` votes for hinted tasks
only.

Two ways to mark tasks, both root-only module parameters:

- **A process:** `echo PID > /sys/module/apple_cpu_memvote/parameters/hint_pid`
  marks every thread of the process (`-PID` clears). Threads and children
  created later inherit the mark (fork copies `task_struct::mem_demand`,
  0051) and exec keeps it, so a wrapper can mark itself and exec the
  program: `tests/pmp-memdemand/memvote-hint -- llama-server ...`.
- **A cgroup (v2):** `echo +/path > .../hint_cgroups` (`-/path` removes,
  `clear` removes all; up to 16, comma or space separated). Tasks in that
  cgroup or below it are hinted. Paths are relative to the cgroup2 root and
  are resolved again every second, so a path that does not exist yet, or a
  cgroup removed and created again (a unit restarting), gets the hint when
  it appears. Reading `hint_cgroups` lists each path as `active` or
  `pending`.

A mark takes effect at the task's next context switch.

### With systemd

Register a slice once and put units in it:

```
# /etc/modprobe.d/memvote-hint.conf
options apple_cpu_memvote hint=1 hint_cgroups=/membound.slice

# a unit, or a drop-in: systemctl edit llama.service
[Service]
Slice=membound.slice
```

The slice's cgroup exists while a unit runs in it; the driver picks it up
within a second. For a single unit without a slice, an `ExecStartPost=+`
line can write `+/system.slice/<unit>.service` (the `+` runs it as root).

## Why this mechanism

| option | needs | verdict |
|---|---|---|
| a cpu-cgroup interface file (`cpu.mem_bound`) | changes to the cgroup cpu controller and `task_group`, a cgroup ABI | too invasive for one driver's policy |
| a `sched_setattr()` flag (uclamp-style) | a UAPI flag and scheduler core changes | same; and setting it from systemd needs `CPUSchedulingPolicy`-like support |
| `prctl()` | a new UAPI number, core code | ABI for a driver detail |
| **module parameters: PID and cgroup paths** | the per-task byte of 0051 and the driver | chosen |

The chosen form needs no core change beyond 0051's byte, gives fork
inheritance for free, covers systemd units through cgroup paths, and can
be dropped or replaced (for example by a generic scheduler attribute) if
one appears upstream. Its costs: it is root-only, and a cgroup is matched
by path, re-resolved every second, rather than by a property of the cgroup
itself.

## Implementation

- The context-switch probe (shared with `mode=task`, registered only while
  hints or the task mode are armed) tests the incoming task's byte and,
  while cgroups are registered (a static key), `task_under_cgroup_hierarchy()`
  against each registered cgroup under RCU. A CPU's hinted state changes
  only on a transition; the cluster's count then sets the hint source's
  request, and a rise queues the engine's irq_work.
- Registered cgroups hold a reference; the published set is replaced by
  RCU, and a replaced or removed cgroup is put after a grace period.
- `APPLE_CPU_MEMVOTE` now depends on `CGROUPS` (always on in Fedora's
  kernels).
- `hint_pid` sets the byte on every thread under RCU; a thread created by a
  thread not yet marked while the loop runs can be missed (write the PID
  again).

## Testing

Two hardware rounds on an M1 Max with the test kit (`tests/pmp-memdemand`,
policies `hint-only` and `auto+hint`): a hinted STREAM got full bandwidth
(one thread 75/82 GB/s copy/triad with the fixed kit), hinted 5 ms bursts
24.9-25.3 GB/s (20.2 under `auto` alone), a hinted thread moving between
clusters had its full bandwidth from its first 2 ms on each cluster, and
un-hinted sha256 on 10 threads raised no request (power as `off`). The
context-switch probe cost ~0.01 us per switch (pipe 1.54 against 1.53 us).
A hinted compute-bound job costs what its request costs (+3.7 W for a
mat-vec in the first round): a hint is a promise that the job is
memory-bound.
