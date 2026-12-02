# PMP vote policies: fabric/DRAM power in the energy model

| | |
|---|---|
| patch | `0057-soc-apple-cpu-memvote-Add-the-requests-fabric-DRAM-p.patch` (needs 0053) |
| switch | `em=1` (default 0), in any `mode` |
| parameters | `em_model` (`static`), `em_power`, `em_interval_ms` (200) |
| status | compile-tested; power table mostly **placeholders** |

## What it does

Energy-aware scheduling (EAS) chooses CPUs by the energy model (EM) of
each cluster, which on Apple silicon comes from the device tree's
`opp-microwatt` values: CPU power only. A cluster's bandwidth request costs
fabric and DRAM power on top (about 2.4 W for the top step under
compute-bound load on an M1 Max). With `em=1` the driver adds that power to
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
`kbps` costs `mW` for the whole cluster. Default
`64000000:600,128000000:1200,4294967295:2400`:

| step | provider request (0033) | mW | source |
|---|---|---|---|
| up to 64 GB/s | fabric 1 | 600 | **placeholder** |
| up to 128 GB/s | fabric 2 | 1200 | **placeholder** |
| above | fabric 3 + DRAM controller 3 | 2400 | measured: system power with one cluster's request held under sha256 on 10 threads, M1 Max (+2.4 W) |

The measurement of the lower steps (and of the top step on M1 Pro) is
pending; set them with `echo ... > /sys/module/apple_cpu_memvote/parameters/em_power`.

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

## Testing

Compile-tested. Hardware: `/sys/kernel/debug/energy_model/cpu*/ps:*/power`
and `cost` before and after `em=1`; power and placement for `sha256x10`,
`matvec`, `stream1` in the test kit.
