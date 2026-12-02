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
driver, and lowers the default target residency from 10,000 us to
1,000 us after the measurements [below](#results):

| parameter | default | driver before the patch | range |
|---|---|---|---|
| `cpuidle_apple.pd_residency_us` | 1000 | 10000 | 2-1000000 |
| `cpuidle_apple.pd_exit_latency_us` | 10 | 10 | 2-1000000 |

Both can be given on the kernel command line and written at run time as
root, in `/sys/module/cpuidle_apple/parameters/`. The values in effect show
in `/sys/devices/system/cpu/cpu*/cpuidle/state1/residency` and `latency`.
`cpuidle_apple.pd_residency_us=10000` restores the driver's old
behaviour. When a parameter differs from its default at boot, the driver
logs the values in effect (`cpuidle-apple: power-down state: ...`).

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
of about 0.3-1 ms; the A/B [below](#results) chose 1 ms.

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
- **Keeping 10 ms as the default** and setting 1 ms per machine: the
  saving showed in every load tested and the cost is tens of
  microseconds of wakeup latency, so the lower value is the better
  default; the parameter keeps 10 ms one command-line option away.
- **500 or 300 us:** equal to 1 ms within the noise at idle and under the
  timer load, and noisier under the light load. 1 ms keeps a margin over
  the measured cost of a power-down (below) and still covers the 2 ms
  periodic case, where 3 ms no longer helps.
- **Separate values for efficiency and performance cores:** the numbers
  above differ a lot between them, but the driver registers one driver for
  all CPUs. Per-core-type values would need one driver per CPU type
  (`CPU_IDLE_MULTIPLE_DRIVERS` is already selected). At 1 ms both core
  types spent 93-100% of their idle time powered down in the tests, so
  separate values have little left to gain.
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

## Results

An M1 Max laptop (MacBook Pro 16", t6001, PMP running), a test build of
7.3.4 with 0041-0043 and this project's PMP patches, on AC with the display on at a fixed low
backlight, desktop session idle. Residencies were switched at run time
and interleaved, 7 conditions x 4 rounds (order reversed every other
round). Each condition: 15 s to settle, then

- **idle**: 150 s;
- **light**: 60 s with one unpinned thread waking every 2 ms to spin for
  200 us;
- **timers**: 60 s with a SCHED_FIFO thread pinned to every CPU, each
  waking every 5 ms (a small cyclictest; 120,000 wakeups a segment, none
  missed).

Power is SMC Total System Power at 1 Hz, the mean of the four rounds' segment means
with its 95% confidence interval; "vs 10000" is paired per round. "E PD"
is the share of the efficiency cores' idle time spent powered down
(from the `cpuidle` counters). Exit latency stayed 10 us; menu governor
unless noted.

Idle:

| residency (us) | W | vs 10000 | E PD | P PD |
|---|---|---|---|---|
| 10000 (old default) | 4.317 ± 0.069 | | 54% | 98.8% |
| 3000 | 4.175 ± 0.079 | -0.142 ± 0.044 | 95% | 99.8% |
| **1000** | 4.184 ± 0.067 | **-0.133 ± 0.080** | 99% | 99.8% |
| 500 | 4.147 ± 0.087 | -0.170 ± 0.062 | 99.9% | 100% |
| 300 | 4.160 ± 0.057 | -0.157 ± 0.068 | 99.9% | 100% |

Light load (2 ms period); wakeup latency of the load's thread, including
50 us of timer slack:

| residency (us) | W | vs 10000 | E PD | wakeup p50 / p99 (us) |
|---|---|---|---|---|
| 10000 | 4.289 ± 0.120 | | 35% | 67.8 / 75.2 |
| 3000 | 4.257 ± 0.100 | -0.031 ± 0.026 | 51% | 67.8 / 76.0 |
| **1000** | 4.168 ± 0.058 | **-0.121 ± 0.076** | 93% | 89.5 / 96.8 |
| 500 | 4.154 ± 0.032 | -0.135 ± 0.127 | 98% | 89.5 / 98.8 |
| 300 | 4.191 ± 0.131 | -0.097 ± 0.144 | 99% | 89.5 / 98.8 |

Per-CPU 5 ms timers; timer wakeup latency over all CPUs:

| residency (us) | W | vs 10000 | E / P PD | wakeup p50 / p99 / p99.9 / max (us) |
|---|---|---|---|---|
| 10000 | 7.797 ± 1.034 | | 0% / 0.4% | 9.2 / 19.0 / 22.0 / 204 |
| 3000 | 4.718 ± 0.140 | -3.08 ± 1.11 | 79% / 86% | 21.0 / 79.2 / 83.8 / 624 |
| **1000** | 4.387 ± 0.124 | **-3.41 ± 1.13** | 96% / 98.5% | 22.2 / 79.2 / 85.0 / 120 |
| 500 | 4.335 ± 0.130 | -3.46 ± 0.97 | 99.5% / 99.7% | 25.2 / 70.2 / 79.2 / 572 |
| 300 | 4.366 ± 0.114 | -3.43 ± 1.12 | 99.7% / 99.8% | 27.0 / 68.2 / 78.5 / 242 |

Reading:

- The parameter does what it says, and the counters separate the
  conditions clearly: with 10 ms, the efficiency cores spend about half
  their idle time in WFI, and under the per-CPU timers every core stays
  in WFI; at 1 ms, 93-100% of idle time is spent powered down.
- **Idle:** every residency of 3 ms or less saves 0.13-0.17 W (3-4%),
  with confidence intervals clear of zero; 300-3000 us cannot be told
  apart.
- **Light load:** with 2 ms gaps, 3 ms no longer helps (the gaps are
  shorter than the target); 1 ms and 500 us save about 0.12-0.14 W.
- **Periodic per-CPU timers** are where 10 ms hurts most: no core reaches
  the power-down state, which costs 3.1-3.5 W (70-80%) more than any
  residency of 3 ms or less. It is a stress case, but the same thing
  happens on a smaller scale to any core whose wakeups come a few
  milliseconds apart.
- **Cost:** a wakeup from the power-down state instead of WFI adds about
  12-16 us at the median (timer wakeups 9 -> 21-27 us) and 50-60 us at
  p99 (19 -> 68-79 us); the maximum stayed under 1 ms (120 us at 1 ms).
  The declared exit latency (10 us) is below the measured extra cost;
  that matters only for PM QoS latency limits.
- **TEO** instead of menu: at 10 ms at most -0.09 ± 0.05 W at idle and
  nothing under the light or timer loads; at 1 ms equal to menu at 1 ms
  (idle -0.139 ± 0.030 W, timers -3.41 W). TEO doubled the efficiency
  cores' idle entries under the light and timer loads. Menu stays the
  governor ([cpu-power-ab.md](cpu-power-ab.md)).
- The PMP's bandwidth requests did not change: no cluster held one for
  more than 0.2% of any segment.

Hence the default of 1 ms: it saves power in every case tested and
keeps the 2 ms periodic case, which 3 ms loses; 500 us gains nothing
measurable over it.

Not measured: interrupt wakeups (network round-trip times), the
latency of real interactive services, battery operation, and other
SoCs. The values were chosen on t6001 only; every SoC the driver loads
on gets the new default.

## Tested

- Compiled with this project's 16k configuration (the prep check and
  `scripts/kernel-build-check.sh`, `W=1` for the touched file).
- The A/B above, on a kernel with the parameter (run-time writes of
  10000, 3000, 1000, 500 and 300 us, and governor switches, over 2.5
  hours, no warnings); the default of 1 ms itself was set by run-time
  writes there, not booted.

## Hardware

Every SoC the driver loads on (`apple,t8103`, `t8112`, `t8122`, `t6000`,
`t6001`, `t6002`, `t602x`, `t603x`).

## Upstream and provenance

This project's own change to the Asahi tree's driver (`cpuidle-apple` is
not in mainline). Not submitted anywhere. Written with an AI assistant
(the patch's `Assisted-by:` tag).

## Pull requests

#36 (the patch, the 1 ms default and the A/B results).
