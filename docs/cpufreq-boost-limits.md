# cpufreq boost: the limit after boost is turned off, and the capacity reference frequency

Kernel patches:

- `0042-cpufreq-Lower-cpuinfo.max_freq-again-when-software-b.patch`
- `0043-arch_topology-Include-boost-frequencies-in-the-capac.patch`

How to use them in a measurement: [cpu-power-ab.md](cpu-power-ab.md).

## Background

`apple-soc-cpufreq` builds each cluster's frequency table from the device
tree's OPPs. On M1-family SoCs the performance clusters' top OPPs are
marked `turbo-mode` (t600x: 3132, 3168 and 3228 MHz above 3036 MHz); the
cpufreq core flags those as boost frequencies. Boost is off at boot
(`/sys/devices/system/cpu/cpufreq/boost` = 0): the performance clusters'
`cpuinfo_max_freq` and `scaling_max_freq` are 3036000, and
`scaling_boost_frequencies` lists the three turbo OPPs. Writing 1 to
`boost` calls the driver's `set_boost`, which is the core's software helper
`cpufreq_boost_set_sw()`, and the limit rises to 3228000. This project
leaves boost off by default.

## 0042: boost=0 after boost=1 left the boost limit

**Symptom** (seen on an M1 Pro with 7.3.1, and the code is the same in
7.3.4 and in mainline as of December 2026): after `echo 1 > boost` and
`echo 0 > boost`, the performance clusters keep `cpuinfo_max_freq` and
`scaling_max_freq` at 3228000 instead of 3036000. Boost reads as off but
stays in effect; the cap had to be written back by hand
(`scaling_max_freq`).

**Root cause.** `cpufreq_boost_set_sw()` recomputes the policy limits with
`cpufreq_frequency_table_cpuinfo()`. Since mainline `538b0188da46`
("cpufreq: ACPI: Set cpuinfo.max_freq directly if max boost is known",
5.12), that function only ever raises `cpuinfo.max_freq`, so acpi-cpufreq
can put it above its table. With boost going off it computes 3036000 from
the non-boost entries, finds `cpuinfo.max_freq` at 3228000 and keeps it.
`policy_set_boost()` then sets the policy's boost QoS limit to
`cpuinfo.max_freq`, which keeps `scaling_max_freq` at 3228000 too.

**Fix.** `cpufreq_boost_set_sw()` sets `cpuinfo.max_freq` to the highest
table frequency allowed in the new boost state, after
`cpufreq_frequency_table_cpuinfo()` has checked the table and set the
minimum. Every driver that uses the helper (apple-soc, cpufreq-dt,
loongson3, powernv, qcom-cpufreq-hw, scmi) takes `cpuinfo.max_freq` from
its table alone, so this is what they expect; drivers that set their own
value above the table (acpi-cpufreq, cppc, amd-pstate) have their own
`set_boost` and are not affected.

**Alternatives.** Making `cpufreq_frequency_table_cpuinfo()` assign the
value unconditionally was posted upstream as part of Pierre Gondois's boost
QoS series ("cpufreq/freq_table: Allow decreasing cpuinfo.max_freq", RFC
v6 4/4, March 2026); the reviewer left that part to the maintainer because
it could break acpi-cpufreq, and it was not merged with the rest of the
series. Fixing it in `cpufreq_boost_set_sw()` keeps the change to the
drivers that need it. A driver-local `set_boost` in apple-soc-cpufreq would
work too, but the bug is in the shared helper.

## 0043: schedutil never asks for a boost frequency

**Root cause.** The scheduler's capacity reference frequency
(`capacity_freq_ref`, read through `arch_scale_freq_ref()`) is set in
`drivers/base/arch_topology.c` when a cpufreq policy is created, from
`cpuinfo.max_freq`. Boost is off then, so on these machines it is 3036 MHz
for the performance cores, and it is never changed. Three things follow:

- schedutil maps a CPU's utilization onto that reference
  (`get_next_freq()`), and the utilization it uses is capped at the CPU's
  capacity (`sugov_effective_cpu_perf()`). The highest frequency it ever
  requests is therefore the reference, 3036 MHz, which the table resolves
  to 3036 MHz, with boost on or off. With boost on and the schedutil
  governor (the default), the boost frequencies are allowed but never
  chosen; only governors that go to the policy maximum (performance) use
  them.
- Frequency invariance (`topology_set_freq_scale()`) scales a boost
  frequency above full scale (3228/3036 of `SCHED_CAPACITY_SCALE`).
- The Energy Model is registered from all OPPs and gives full capacity to
  the highest one (3228 MHz), while the scheduler gives it to 3036 MHz.

**Fix.** The reference becomes the highest frequency in the policy's table,
boost frequencies included, when that is above `cpuinfo.max_freq`. It is
still set once, when the policy is created. With boost off, the policy's
lower maximum then shows as cpufreq pressure (`cpufreq_update_pressure()`
already handles a limit below the reference), which lowers the
performance cores' usable capacity by 3036/3228 (about 6%). Capacities
are normalized against the new reference, so on an M1 Max
`cpu_capacity` of the efficiency cores becomes about 456 instead of 485,
and the performance cores stay at 1024. Utilization and capacity scale by
the same factor, so with boost off schedutil picks the same frequencies as
before and capacity comparisons come out the same; with boost on it can
now reach 3228 MHz.

`arch_topology.capacity_ref_boost=0` on the command line restores the old
reference, for comparisons. It is read when the policies are created, so
it is a boot parameter only (`/sys/module/arch_topology/parameters/`
shows it).

**Alternatives.** Dietmar Eggemann's RFC "cpufreq,base/arch_topology:
Calculate cpu_capacity according to boost" (June 2025)
reported the same two problems on Arm boards with boost OPPs and proposed
recomputing the capacity whenever boost is toggled. Vincent Guittot
objected that a capacity that changes at run time breaks PELT's
invariance, and preferred a fixed capacity that either includes the boost
frequencies (so a CPU without boost never reaches full capacity) or lets
capacity go above 1024. This patch takes the first of those. It was not
merged upstream in any form as of December 2026 (mainline
`drivers/base/arch_topology.c` still uses `cpuinfo.max_freq`).

## What to expect

- Boost off (default), both patches: `cpuinfo_max_freq` and
  `scaling_max_freq` 3036000 on the performance clusters, as before.
  `cpu_capacity` of the efficiency cores lower (M1 Max: about 456 instead
  of 485). Frequency choices and power should be the same as without the
  patches; that is part of the A/B.
- `echo 1 > boost`: limits 3228000; under single-threaded load schedutil
  now requests 3132-3228 MHz (`scaling_cur_freq`, or the cpufreq stats in
  `stats/time_in_state`). The hardware may still run lower when more
  cores of the cluster are busy.
- `echo 0 > boost` afterwards: limits back to 3036000.

## Results

An M1 Max laptop (MacBook Pro 16", t6001), a test build of 7.3.4 with
0041-0043, schedutil on every policy, on AC, desktop session idle.

**0042: boost=0 restores the limit.** Performance policies (2 and 6):

| step | `cpuinfo_max_freq` | `scaling_max_freq` |
|---|---|---|
| boot (boost 0) | 3036000 | 3036000 |
| `echo 1 > boost` | 3228000 | 3228000 |
| `echo 0 > boost` | **3036000** | **3036000** |

The efficiency policy stayed at 2064000 throughout.

**0043: capacity and boost residency.** `cpu_capacity` was 456 on the
efficiency cores and 1024 on the performance cores, with boost on and
off (the old reference gives about 485). One sha256 thread (openssl, 16 KiB blocks) pinned
to CPU 2 for 20 s, boost off and on interleaved, three rounds, with
`stats/time_in_state` of policy 2 over each run:

| boost | time at 3228 MHz | throughput (MB/s) | system power (W) |
|---|---|---|---|
| off | 0% (100% at 3036 MHz or below) | 2310.1 ± 3.4 | 7.19 |
| on | 99.4-99.95% (the rest at 3132 MHz) | 2453.5 ± 5.9 | 7.52 |

With boost on, schedutil now runs the thread at the highest boost
frequency: **+6.2% throughput** (3228/3036 = +6.3%) for **+0.33 ±
0.21 W** (paired per round: +0.23, +0.38, +0.38 W), about the same
energy per byte (321 against 326 MB per joule, whole system). Without
0043, schedutil cannot choose them (Root cause above); a comparison
boot without it was not run.

Boost stays off by default: the extra speed costs proportionally more
power, which is a choice for each machine.

Not run: a boot with `arch_topology.capacity_ref_boost=0` (the expected
result is that boost on never reaches 3132-3228 MHz under the same load),
boost under multi-threaded load, and the M1 Pro latency-bound workload
from the earlier A/B (Limitations).

## Tested

- Compiled with this project's 16k configuration (the prep check and
  `scripts/kernel-build-check.sh`, `W=1` for the touched files).
- On an M1 Max laptop as above (boost toggled at run time several times
  in one boot, no warnings).

## Limitations

- 0043 changes the reference for every arm64 system whose cpufreq table
  has boost frequencies and whose capacity comes from the device tree, not
  only Apple ones; this kernel only runs on Apple machines.
- On a system booted with boost on (none of the supported ones), the
  reference was already the boost maximum, and nothing changes.
- An earlier boost-on A/B on an M1 Pro (7.3.1) found no clear difference
  in a latency-bound workload and about +0.3 W. If that machine ran
  schedutil (the default), the boost frequencies could not have been
  chosen without 0043, so that result does not measure boost; it should
  be repeated with 0043.

## Hardware

0042: every machine using apple-soc-cpufreq (and the other drivers listed).
0043: arm64 machines with boost OPPs; on Apple SoCs, those whose device
trees mark `turbo-mode` OPPs (t8103, t8112, t600x, t602x, and the older
A-series trees).

## Upstream and provenance

This project's own changes, written with an AI assistant (the patches'
`Assisted-by:` tags), after checking mainline (as of December 2026) for a
fix to backport: there is none. The upstream discussions above are cited
for context; nothing was taken from their code. Not submitted upstream.

## Pull requests

#36 (both patches and the results above).
