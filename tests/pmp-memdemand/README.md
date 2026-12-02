# PMP vote policies: hardware test kit

For patches 0050-0057 (`apple-cpu-memvote` policies; design in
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
microwatts), `.stats` (`vote_stats` after the run, and the policy
parameters), `.icc` (the interconnect summary, if debugfs is mounted).
The parameters in force before the run are restored at the end.

Workloads (`-w`): `idle` (sleep), `stream1` (one thread on a P core),
`stream1e` (one thread on an E core), `stream10` (all CPUs), `sha256x10`
(compute-bound, all CPUs: a request here only costs power), `bursts` (5 ms
of copying every 55 ms on a P core: reaction time), `migrate` (one copying
thread moving between one CPU per cluster every 50 ms: does the request
follow?), `matvec` (f16 GEMV on all CPUs), `matvec1` (one thread),
`pipe` (context-switch cost on one CPU: the price of the task policy's
probe).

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
  load costs about 2.4 W; `force` shows the cost), and under memory load;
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

- With mode=auto (the default) everything must match the 7.3.4 plus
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
- Kernel log: warnings, "request of ... failed", PMP crashes, hangs. The
  engine's kthread is `apple-memvote` (SCHED_FIFO): it should be nearly
  idle (`worker_s` a few per second at most when nothing changes).
- Suspend/resume and CPU hotplug: not exercised on hardware yet (the
  platform refuses CPU offlining; see docs).

## Numbers still to measure (parameters)

The kit is built so these can be changed between runs without a rebuild:
`min_interval_us` (1000: shortest time between two changes of a cluster's
request; set from the measured vote-to-bandwidth reaction time and the cost
of a write), `hold_ms` (100), `tick_kcyc` (3000 thousand cycles, ~1 ms),
`task_tau_kcyc` (6000), `freq_map`, and `em_power` (only its top step,
2400 mW, is measured; 600 and 1200 mW are placeholders).
