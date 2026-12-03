# PMP vote policies: fabric/DRAM power in the energy model

| | |
|---|---|
| patch | `0057-soc-apple-cpu-memvote-Add-the-requests-fabric-DRAM-p.patch` (needs 0053); measured defaults in `0058-soc-apple-cpu-memvote-Use-the-measured-PMP-timing-le.patch` |
| switch | `em=1` (default 0), in any `mode` |
| parameters | `em_model` (`static`), `em_power`, `em_interval_ms` (200) |
| status | power table measured on an M1 Max (t6001); two hardware rounds: **no measurable effect** on placement, power or bandwidth ([Testing](#testing)) |

## What it does

Energy-aware scheduling (EAS) chooses CPUs by the energy model (EM) of
each cluster, which on Apple silicon comes from the device tree's
`opp-microwatt` values: CPU power only. A cluster's bandwidth request costs
fabric and DRAM power on top (0.8-2.3 W by level under compute-bound load
on an M1 Max). With `em=1` the driver adds that power to
each cluster's EM through the runtime EM interface
(`em_table_alloc()`, `em_dev_compute_costs()`,
`em_dev_update_perf_domain()`), so EAS can weigh a slow core without a
request against a fast core with one.

Per performance state (frequency) of a cluster, the added power is the
power of a request, spread over the cluster's CPUs (the EM is per CPU) and
charged in proportion to the state's performance, i.e. to the work done at
it (the full power at the top state). So every state that pays gets the
same cost increment, and the order of the states' costs, which decides
which frequencies are "inefficient", is kept (see "How the table is
written"). Which states pay:

- `em_model=static` (default): the request the active `mode` would make
  at that frequency if the cluster were memory-bound: nothing below
  `freq_pct` (or the lowest `freq_map` entry), `bw_kbps` (or the
  `freq_map` step) above; everywhere in `mode=force`; nothing in
  `mode=off`. It does not depend on the load, so placement cannot
  oscillate because of it; it does charge compute-bound work too.
- `em_model=live`: the same states, but only while the cluster holds a
  request, with the power of the request it holds. Closer to what is paid;
  but a cluster with a request looks dearer, so EAS may move work, the
  memory-bound task included, to another cluster, which then asks for its
  own request. `em_interval_ms` limits how often a cluster's EM changes.

`em_power` is the power table, `kbps:mW,...` ascending: a request up to
`kbps` costs `mW` for the whole cluster. Default (0058)
`64000000:800,128000000:1610,4294967295:2280`:

| step | provider request (0033) | resulting state (fabric-ps / dcs-ps) | mW | measured cost, idle / sha256 x10 / STREAM 10 threads |
|---|---|---|---|---|
| none | | 3 / 7 | 0 | |
| up to 64 GB/s | fabric 1 | 7 / 7 | 800 | +0.17 / **+0.80** / +3.65 W |
| up to 128 GB/s | fabric 2 | 11 / 7 | 1610 | +0.36 / **+1.61** / +4.81 W |
| above | fabric 3 + DCS 3 | 11 / 9 | 2280 | +0.50 / **+2.28** / +7.72 W |

Measured on an M1 Max (t6001) with the PMP running: SMC total system
power with the same request in all three CPU clusters' slots against no
request, paired 30 s windows, means of 4 pairs (sha256) and 5-6 pairs
(idle, STREAM). The table uses the compute-bound column: there the request
buys nothing, so the delta is the price of the fabric/DRAM state itself;
under STREAM most of the delta is the extra traffic the state allows (the
energy per byte falls from 0.287 J/GB with no request to 0.168 at 11/9).
7/9 (DCS 3 alone: +1.50 W under sha256) is not a provider step. The fabric
and DRAM clocks are shared by all clusters, so the table is the cost of a
state, charged to each cluster that asks for it; with several clusters
asking, the model over-counts. Other SoCs (M1 Pro, M1 Ultra) are not
measured; set their numbers with
`echo ... > /sys/module/apple_cpu_memvote/parameters/em_power`.

Hint requests are not modelled: they follow tasks, not frequencies.

## How the table is written

- At `em=1` (when the PMP runs) the driver records each cluster's EM
  powers as the base. Only EMs in microwatts are touched (Apple's are).
- Each update rebuilds the table from the current one (keeping performance
  values) with base + share per state, clears the copied inefficiency
  flags, recomputes costs and flags, and installs it; an update happens
  only when a share changes. A state whose power is not what the driver
  last wrote (the EM core changed it, e.g. its capacity update) is taken as
  the new base. That read-modify-write is not serialised with the EM
  core's own updates (its mutex is private): a capacity update at the same
  moment can be lost until the next one.
- **Inefficient frequencies are sticky.** Installing a table marks its
  inefficient states in cpufreq (`em_cpufreq_update_efficiencies()`), and
  nothing clears such a mark; schedutil then skips those frequencies. So
  an update that would make a state inefficient that was not before
  `em=1` is refused, with a one-time warning. With the proportional share
  and `em_power`/`freq_map` rising with bandwidth this does not happen;
  other shapes, or rounding, can trigger the refusal.
- `em=0`, driver removal and shutdown write the base powers back (retried
  once; a failure is logged and the added power then stays until
  restart).
- Updates run from a work item, at most every `em_interval_ms` per cluster;
  `vote_stats` counts them (`em_updates`). The static model is refreshed
  when settings change (checked every second while armed).

## Caveats

- Charging in proportion to performance understates the request's power
  at low states (the fabric does not run slower with the CPU); it is what
  keeps the states' efficiency order. Watch the frequency residency with
  `em=1` anyway, and the kernel log for the refusal warning.
- The static model biases all work away from the upper states of every
  cluster; the live model can move memory-bound tasks between clusters.
  Which is better is for the A/B (`auto+em`, `task+em-live` in the test
  kit) to show; both are off by default.
- EAS is active only when the system is not overutilized; under full load
  the EM has no effect on placement.

## When it can show

EAS chooses a CPU when a task wakes up, and only while the system is not
overutilized. In the first hardware test `em=1` updated the energy model
(`em_updates` counted it) but changed nothing visible, and could not have:
the single-thread workloads were pinned, and STREAM, sha256 and mat-vec ran
on every CPU. The test kit now has `bursts-free`, an unpinned task that
wakes every 55 ms for 5 ms of copying, with the share of its bursts that
ran on the E cluster (`e_share`), and saves the energy model as EAS saw it
(`<workload>.em`: `power` and `cost` per state) with every run, so a run
can show both that the table changed and whether placement followed.
`vote_stats_reset` also clears `em_updates` (it did not in the first
version).

## Testing

Two hardware rounds on an M1 Max. **No measurable effect.**
- First round: the energy model was updated (`em_updates` counted it), but
  the workloads were pinned or used every CPU, so placement could not
  change; power and bandwidth matched the same policies without `em=1`.
- Second round, with the unpinned `bursts-free` workload: the share of
  bursts placed on the E cluster was 0.99 under `auto` and 0.98 under
  `auto` + `em=1`, 0.99 under `task` and 0.98 under `task` + `em=1`
  (`em_model=live`); burst bandwidth 10.9-11.1 GB/s in every case. No
  "would make CPU performance states inefficient" refusal, no other
  kernel message.

So no benefit is claimed. `em=1` stays in, off by default, for further
experiments (other workloads, measured `em_power` on other SoCs, or a
model that charges the requests to tasks rather than to frequencies).
