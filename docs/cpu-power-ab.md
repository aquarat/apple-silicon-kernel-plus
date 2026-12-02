# CPU idle and frequency power: A/B switches and how to measure them

Since `7.3.4` with patches 0041-0043, every CPU power option this project
is evaluating can be switched on a running kernel or on the kernel command
line, without a rebuild. The defaults are those of earlier builds, except
two:

- the power-down idle state's target residency (0041) is 1000 us instead
  of 10000 us, after the A/B [below](#results);
- the scheduler's capacity reference frequency (0043), which is a fix and
  changes nothing measurable while boost is off.

Documents of the patches:
[cpuidle-apple-pd-residency.md](cpuidle-apple-pd-residency.md) (0041),
[cpufreq-boost-limits.md](cpufreq-boost-limits.md) (0042, 0043).

## The switches

| what | default | command line | at run time (as root) |
|---|---|---|---|
| power-down state target residency (0041) | 1000 us (10000 before 0041) | `cpuidle_apple.pd_residency_us=10000` | `echo 10000 > /sys/module/cpuidle_apple/parameters/pd_residency_us` |
| power-down state exit latency (0041) | 10 us | `cpuidle_apple.pd_exit_latency_us=20` | `echo 20 > /sys/module/cpuidle_apple/parameters/pd_exit_latency_us` |
| cpuidle governor: menu or TEO (config) | menu | `cpuidle.governor=teo` | `echo teo > /sys/devices/system/cpu/cpuidle/current_governor` |
| CPU boost frequencies (0042) | off | none | `echo 1 > /sys/devices/system/cpu/cpufreq/boost` |
| boost frequencies in the capacity reference (0043) | on | `arch_topology.capacity_ref_boost=0` turns it off | no |
| lazy RCU callbacks (config) | off | `rcutree.enable_rcu_lazy=1` together with `rcu_nocbs=all` | no |
| callback offloading alone | off | `rcu_nocbs=all` | no |
| power-efficient workqueues (Fedora's config) | off | `workqueue.power_efficient=1` | no |

Notes:

- **Power-down residency and latency** take 2-1000000 us. Each write
  pauses cpuidle for about an RCU grace period and re-creates the
  `cpuidle/state*` sysfs directories, as a governor switch does; their
  counters are kept.
- **TEO** is built in beside menu (`CONFIG_CPU_IDLE_GOV_TEO=y`); menu keeps
  the higher rating, so it stays the default. A governor switch at run
  time restarts the governors' statistics. `available_governors` in the
  same directory lists both.
- **Boost** is off by default. With 0042, writing 0 after 1 brings
  `cpuinfo_max_freq` and `scaling_max_freq` back to the non-boost maximum
  (3036000 on t600x performance clusters). With 0043, schedutil can choose
  the boost frequencies; without it, it never does.
- **Lazy RCU** (`CONFIG_RCU_LAZY=y`, `CONFIG_RCU_LAZY_DEFAULT_OFF=y`)
  batches RCU callbacks for up to about 10 s on CPUs whose callbacks are
  offloaded, so it needs `rcu_nocbs=` as well (`all`, or a CPU list such
  as `0-9`). Offloading on its own moves callback work to `rcuo*`
  kthreads and changes power and latency by itself, so compare three
  boots: neither, `rcu_nocbs=all`, and `rcu_nocbs=all
  rcutree.enable_rcu_lazy=1`.
- **Power-efficient workqueues** let `WQ_POWER_EFFICIENT` work run on any
  CPU instead of the one that queued it. It is already forced on when
  `nohz_full=` is in use.

Check what is in effect:

```sh
cat /sys/module/cpuidle_apple/parameters/pd_residency_us \
    /sys/module/cpuidle_apple/parameters/pd_exit_latency_us
cat /sys/devices/system/cpu/cpu0/cpuidle/state1/residency   # same value, from cpuidle
cat /sys/devices/system/cpu/cpuidle/current_governor
cat /sys/devices/system/cpu/cpufreq/boost
cat /sys/module/arch_topology/parameters/capacity_ref_boost
cat /sys/module/rcutree/parameters/enable_rcu_lazy /sys/devices/system/cpu/nohz_full
cat /sys/module/workqueue/parameters/power_efficient
grep -o 'rcu_nocbs=[^ ]*' /proc/cmdline
```

## What to measure

**Whole-machine power.** On the Mac Studio and the MacBook Pros the SMC
reports it through `macsmc_hwmon`: the `hwmon` directory whose `name` is
`macsmc_hwmon`, channel with `power*_label` = `Total System Power`,
`power*_input` in microwatts. Sample it once a second. Idle differences
of interest here are a few hundred milliwatts against a few watts, so
use long segments, and interleave the two settings (A B A B ...) rather
than running one after the other, to cancel slow drifts (temperature,
background jobs).

**Idle-state statistics.** Per CPU and state, in
`/sys/devices/system/cpu/cpu*/cpuidle/state*/`:

- `usage`: entries; `time`: total microseconds in the state;
- `above`: entries that ended before the state's target residency (the
  state was too deep for that idle period);
- `below`: entries where a deeper state would have fitted (too shallow);
- `residency` and `latency`: the values in effect.

Take a snapshot at the start and end of each segment and use the
differences: share of idle time per state, average stay
(`time / usage`), entries per second, and the `above`/`below` fractions.

**Wakeup latency.** A shorter residency puts more idle periods into the
power-down state, and each wakeup from it costs its exit latency. Measure
what users of the machine would notice:

- timer wakeups: `cyclictest -m -q -D 300 -i 2000 -t <cpus> -a` (from
  rt-tests, in a container) on an otherwise idle machine; compare the
  latency histograms, not just the maxima;
- interrupt wakeups: round-trip times of `ping -i 0.2` from another
  machine on the same link (each echo arrives at an idle CPU);
- the latency of the machine's own interactive services, if it has any.

**For boost:** `scaling_cur_freq` and `stats/time_in_state` of each
performance-cluster policy under a single-threaded load, the load's
throughput, and power. With boost on and 0043, the boost frequencies
should appear in `time_in_state`.

A minimal interleaved run for the residency (as root; sets the default
again at the end):

```sh
P=/sys/module/cpuidle_apple/parameters/pd_residency_us
H=$(grep -l macsmc_hwmon /sys/class/hwmon/hwmon*/name | xargs dirname)
for i in 1 2 3; do
  for r in 10000 1000; do
    echo $r > $P
    grep -r . /sys/devices/system/cpu/cpu*/cpuidle/state*/{usage,time,above,below} > idle-$r-$i.start
    for s in $(seq 600); do echo "$(date +%s) $r $(cat $H/power1_input)"; sleep 1; done >> power.log
    grep -r . /sys/devices/system/cpu/cpu*/cpuidle/state*/{usage,time,above,below} > idle-$r-$i.end
  done
done
echo 1000 > $P
```

(Check that `power1` is the `Total System Power` channel on the machine
first; drop the first seconds of each segment when averaging.)

## Baseline data

Idle statistics of an always-on M1 Max Mac Studio (10 cores: CPUs 0-1
efficiency cores, 2-5 and 6-9 the two performance clusters), running a
Thunderbolt network bridge and a few services, on 7.3.4 `plus5` with the
defaults (menu governor, 10 ms power-down residency), 13.2 days since
boot:

| CPU | WFI share of idle time | average WFI stay | idle entries per second | average power-down stay | power-down entries shorter than the target |
|---|---|---|---|---|---|
| 0 (E) | 70.3% | 469 us | 1,383 | 3.8 ms | 87.1% |
| 1 (E) | 71.3% | 471 us | 1,393 | 3.9 ms | 86.7% |
| 2 (P0) | 7.7% | 244 us | 353 | 16.7 ms | 66.2% |
| 3 (P0) | 7.0% | 235 us | 325 | 21.5 ms | 63.7% |
| 4 (P0) | 6.4% | 229 us | 307 | 22.0 ms | 63.3% |
| 5 (P0) | 6.0% | 223 us | 296 | 22.6 ms | 63.0% |
| 6 (P1) | 7.2% | 239 us | 325 | 21.7 ms | 62.1% |
| 7 (P1) | 6.4% | 229 us | 305 | 23.0 ms | 62.2% |
| 8 (P1) | 5.8% | 220 us | 289 | 23.3 ms | 62.4% |
| 9 (P1) | 5.4% | 214 us | 278 | 23.4 ms | 62.3% |

`below` (WFI entries where the power-down state would have fitted) was
between 3 and 2,247 per CPU in total, against 270 million to 1.5 billion
WFI entries: with a 10 ms residency, almost no WFI stay is long enough to
count.

Reading: the efficiency cores take most of the wakeups, spend most of
their idle time clock-gated, and 87% of their power-down entries are
shorter than the 10 ms target, with an average power-down stay of under
4 ms. The performance cores spend over 90% of their idle time powered
down. A lower target residency should mainly move the efficiency cores'
idle time from WFI to power-down; whether that lowers power, and what it
does to wakeup latency, is what the A/B measures. The power analysis
that led to these switches suggested trying about 300-1000 us. The
machine is never fully idle (the bridge forwards traffic all the time),
which is the kind of load the efficiency-core numbers come from.

## Results

An M1 Max laptop (MacBook Pro 16", t6001, PMP running), a test build of
7.3.4 with 0041-0043, on AC, desktop session idle, December 2026. The
run-time switches were interleaved within one boot. Details and every
condition are in the patches' documents.

| switch | result | default |
|---|---|---|
| power-down residency (0041) | 1000 us against 10000 us: -0.13 ± 0.08 W at idle (4.32 -> 4.18 W), -0.12 ± 0.08 W with one thread waking every 2 ms, 4.4 instead of 7.8 W with a 5 ms timer on every CPU. Timer wakeups 9 -> 22 us at the median, 19 -> 79 us at p99, maximum 120 us. 3000 us loses the 2 ms case; 500 and 300 us equal 1000 within the noise ([details](cpuidle-apple-pd-residency.md#results)) | **1000 us** (was 10000) |
| TEO governor | at 10000 us at most -0.09 ± 0.05 W at idle, nothing under the light or timer loads; at 1000 us the same as menu at 1000 us. It doubled the efficiency cores' idle entries under load | menu (unchanged) |
| boost (0042, 0043) | boost 1 -> 0 restores 3036000; with boost on, schedutil ran a single thread at 3228 MHz 99.4-99.95% of the time: +6.2% throughput for +0.33 ± 0.21 W ([details](cpufreq-boost-limits.md#results)) | off (unchanged) |
| lazy RCU, `rcu_nocbs=all`, `workqueue.power_efficient=1` | not measured yet (boot parameters) | off (unchanged) |

With 1000 us the governor makes no measurable difference, so menu
stays. Boost stays off: it buys single-thread speed at a proportional
power cost, which is a choice for the machine's owner, not a default.
