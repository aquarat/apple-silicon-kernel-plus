# cpuidle-apple: tunable power-down residency and exit latency

Kernel patch `0041-cpuidle-apple-Make-the-power-down-state-s-timing-tun.patch`.
How to use it in a measurement: [cpu-power-ab.md](cpu-power-ab.md).

## What it does

`cpuidle-apple` (the Asahi tree's cpuidle driver for Apple SoCs, built in:
`CONFIG_ARM_APPLE_CPUIDLE=y`) has two idle states:

| state | name | what | exit latency | target residency |
|---|---|---|---|---|
| 0 | `WFI` | clock-gated | 1 us | 1 us |
| 1 | `CPU PD` | deep WFI: the core (and with it, its cluster) can power down | 10 us | 10,000 us |

The patch makes the power-down state's two numbers parameters of the
driver:

| parameter | default | range |
|---|---|---|
| `cpuidle_apple.pd_residency_us` | 10000 | 2-1000000 |
| `cpuidle_apple.pd_exit_latency_us` | 10 | 2-1000000 |

Both can be given on the kernel command line and written at run time as
root, in `/sys/module/cpuidle_apple/parameters/`. The values in effect show
in `/sys/devices/system/cpu/cpu*/cpuidle/state1/residency` and `latency`.
The defaults are the driver's values, so nothing changes unless a
parameter is set.

## Why

The governor (menu by default) picks the power-down state only when it
expects the CPU to stay idle for at least the target residency, here
10 ms. That number decides how often the cores power down at all, and
nobody has measured whether 10 ms is the break-even point on this
hardware.

Idle statistics of an always-on M1 Max Mac Studio (a Thunderbolt network
bridge and a few services), 13.2 days since boot, with the defaults and
the menu governor, from `/sys/devices/system/cpu/cpu*/cpuidle/state*/`:

| CPUs | share of idle time in WFI | average WFI stay | idle entries per second | average power-down stay | power-down entries shorter than the target ("above") |
|---|---|---|---|---|---|
| 0-1 (efficiency cores) | 70-71% | 470 us | 1,380-1,390 | 3.8 ms | 87% |
| 2-5 (first performance cluster) | 6-8% | 223-244 us | 296-353 | 16.7-22.6 ms | 63-66% |
| 6-9 (second performance cluster) | 5-7% | 214-239 us | 278-325 | 21.7-23.4 ms | 62% |

(Per CPU, and how they were read: [cpu-power-ab.md](cpu-power-ab.md#baseline-data).)

The efficiency cores, which take most of the interrupts, spend most of
their idle time clock-gated rather than powered down, and most of their
power-down stays are shorter than the target anyway. A lower target
residency would put more of those idle periods into the power-down
state. Whether that saves power depends on what a power-down and the
wakeup from it cost, which only a measurement can tell; that is what
the parameters are for. The power analysis behind this suggested values
of about 0.3-1 ms; the default will be chosen after the hardware A/B.

## Design

- **Boot parameter:** the value is stored when the command line is parsed
  and written into the state before the driver registers (probe), so the
  cpuidle core derives its nanosecond fields from it as usual.
- **Run-time change:** cpuidle has no call to change a registered
  driver's states, and they are read without a lock: by the governors in
  the idle loop, by `cpuidle_enter_state()` for the `above`/`below`
  counters, and by the scheduler (`exit_latency`, under RCU). Ladder also
  derives per-device thresholds from them when a device is enabled. The
  write therefore does what the core does for a governor switch, with the
  exported calls documented for that use: `cpuidle_pause_and_lock()`
  (idle CPUs are woken and use the default idle routine; RCU readers
  are waited for), `cpuidle_disable_device()` for every enabled CPU,
  the new values, `cpuidle_enable_device()` again (which restarts the
  governor's per-CPU statistics from the new values) and
  `cpuidle_resume_and_unlock()`. Each write takes about one RCU grace
  period.
- The parameters are serialised by the kernel parameter lock; probe holds
  it too, so a write cannot race with registration.
- The lower bound (2 us) keeps the power-down state above WFI's 1 us in
  both numbers: the cpuidle core expects exit latencies and residencies
  to grow with the state index.

Alternatives considered:

- **Read-only parameters** (boot only): simpler, but every A/B step would
  need a restart, and the effect is only visible over minutes of idle
  time, so interleaved run-time comparisons give much better data.
- **Changing the default now:** not without measurements.
- **Separate values for efficiency and performance cores:** the numbers
  above differ a lot between them, but the driver registers one driver for
  all CPUs. Per-core-type values would need one driver per CPU type
  (`CPU_IDLE_MULTIPLE_DRIVERS` is already selected). Worth doing if the
  A/B shows the two want different values.
- **Device tree idle states** (`idle-states`, as `cpuidle-psci` and
  `dt_idle_states` use): would move the numbers into the boot loader's
  device tree; out of scope for an A/B knob.

## Notes for testing

- A run-time write re-creates the `cpuidle/state*` sysfs directories of
  every CPU, as a governor switch does. The counters in them (`usage`,
  `time`, `above`, `below`) are kept, so take counter snapshots before
  and after each segment, not across a write.
- A write that cannot enable a CPU's cpuidle device again (out of memory
  for its sysfs files) returns the error and logs the CPU; that CPU then
  idles in plain WFI until the next write.
- The values are not checked against each other: an exit latency above
  the residency is accepted. PM QoS latency limits compare against the
  exit latency, so a high `pd_exit_latency_us` keeps CPUs out of the
  power-down state under such a limit.

## Tested

- Compiled with this project's 16k configuration (the prep check and
  `scripts/kernel-build-check.sh`, `W=1` for the touched file).
- Not yet run on hardware: the A/B on an M1 Max is the next step, and its
  results go here.

## Hardware

Every SoC the driver loads on (`apple,t8103`, `t8112`, `t8122`, `t6000`,
`t6001`, `t6002`, `t602x`, `t603x`).

## Upstream and provenance

This project's own change to the Asahi tree's driver (`cpuidle-apple` is
not in mainline). Not submitted anywhere. Written with an AI assistant
(the patch's `Assisted-by:` tag).

## Pull requests

To be added.
