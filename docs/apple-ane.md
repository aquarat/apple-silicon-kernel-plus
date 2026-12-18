# M1 Max Neural Engine: explicit-load H13 driver

**Status:** on J314c the packaged driver completed 377,858 H13 jobs with
zero DART fault interrupts. The device PM callbacks passed with the ANE
disabled and enabled. Actual system sleep and wake remain untested.

## Which device tree matters

0070 describes the die-local engine, the three DARTs and six SET/BASE power
controllers. 0071 enables them on the 14-inch M1 Max MacBook Pro (J314c)
and gives each bank a dedicated compatible with no fallback. References
to the already-labelled `ps_ane_sys_cpu` make dtc assign its phandle.
The kernel DTB has the `0x1c000` PMGR range required for those controllers.

On Fedora Asahi, the kernel installs DTBs under
`/usr/lib/modules/<release>/dtb/apple`. The `update-m1n1` tool takes the
configured `DTBS` set, concatenates the trees after m1n1 and appends the
compressed, DT-less U-Boot. At boot m1n1 selects a board tree and applies
machine-specific fixups; U-Boot/EFI hands the resulting tree to Linux.
Selecting a different kernel in GRUB does not redo that step. If
`M1N1_UPDATE_DISABLED=1`, even running the update tool leaves stage 2 alone.
Do not substitute a raw packaged DTB at GRUB: it lacks the loader's
runtime fixups and reservations. Neither this package nor its DKMS build
updates the ESP. There is no early-FDT patch or kernel command-line switch.

## Enable on a suitable test system

Use a recoverable J314c boot with a matching stage-2 tree, a 16 KiB-page
kernel including 0070–0073, and matching kernel-devel. Install `apple-ane`
and follow the [DKMS steps](../packages/apple-ane/README.md). DKMS builds
it for 16K 7.3.4, 7.3.7 and 7.3.8 kernels only (`BUILD_EXCLUSIVE_KERNEL`; 7.3.8
since 0.5.14.8-3, [kernel-7.3.8-rebase.md](kernel-7.3.8-rebase.md), only loaded there,
no jobs run); 7.3.7
was added with the kernel's 7.3.7 rebase (0.5.14.4-2,
[kernel-7.3.7-rebase.md](kernel-7.3.7-rebase.md)) and has since run on
J314c with the `plus1` and `plus2` kernels
([what was tested](apple-ane-performance.md#what-was-tested-on-which-machine)).
Check the
**live** tree first, e.g. under `/sys/firmware/devicetree/base/soc`:
`npu@285c04000` must be available and the three `iommu@2858…` nodes must
each have only `apple,t6001-ane-dart` as their compatible.

`sudo modprobe apple-ane enable=1` registers the client and requests the
explicit-load DART companion. With no enable parameter it returns `ENODEV`.
Neither driver has an OF module alias. Check that `/dev/accel/accel0`
appears and the kernel log shows **all three banks admitted and attached**;
module insertion alone does not prove a successful probe.

0072 limits Linux to SID 0 on each bank and SID 15 on the middle bank:
four owned streams, **44 others**. Before any stream programming it checks
the banks for valid TTBRs, lock, busy command, pending fault, foreign
bypass and foreign remap into an owned table. It logs the enable, control
and TTBR validity state without table addresses. The whole set must pass.
Scoped attach uses direct translation, shared roots, masked invalidation
and a read/modify/write of stream enables. The acknowledged, rate-limited
fault interrupt is the ordinary DART handler. No bank reset or foreign
stream teardown is needed.

The providers retain ownership until restart. In 0073 the first bank saves
only the four owned streams in late suspend, after the consumer quiesces.
Early resume checks all banks before any write: an owned root may be absent
or retain its saved value. After restoring the roots and invalidating just
the owned streams, it restores their controls and enable bits. If admission
or invalidation fails, the client refuses to restart the engine. The
[PM decision](decisions/261203-092100-01-ane-scoped-pm.md) describes the test boundary.
The raw command interface requires a trusted
client, `CAP_SYS_RAWIO` and exclusive open. Do not force removal after a
timeout: the client pins outstanding mappings when completion is unknown.

**Completion events (2026-12-04).** The task manager has two event lines;
each is a FIFO that keeps its newest entries, and its count saturates at
the line's depth: 64 on line 0, 2048 on line 1 (T6001, measured by
stalling the poller). A program that requests an event per task fills
them at the task rate, so a poller descheduled for about a millisecond
finds well over 64 entries on line 1. The client used to treat any count
above 64 as fatal and wedged with `-EIO` while the job was still running
correctly. It now accepts counts up to each line's depth. Line 0's oldest
entries may be lost; the terminal event is a job's newest, so completion
detection is unaffected.

## Busy-queue performance level (0.5.14.5, off by default)

Without a request the engine runs at the level the boot loader left (the
"boot level"). `perf_level=5` makes the driver request level 5 while jobs
arrive and release it `perf_hold_ms` after the last one (default
50 ms). Both can be changed at run time in the device's sysfs
directory (`perf_level`, `perf_hold_ms`); `perf_state` reports the state,
raise and release counts and times, and the clock-control readback.

* **Raise:** the first submit that finds no level requested raises it
  before its job starts. It takes a runtime-PM reference on the engine,
  turns clock control on, holds the engine's PMP power-state report on
  (power domain `perf`), issues the level command and writes the ANE0 DVFS
  request (slot 4) through `apple_pmp_dvfs_request()`. Level 5 reads back
  clock control on and command `0x80000055`.
* **Release:** a delayed work, `perf_hold_ms` after the last completed job,
  and at once on the last close, system sleep and shutdown. The steps run
  in reverse and read back off / `0x80000000`; the engine then autosuspends
  as usual.
* **Locking:** raise and release run under the lock that serialises jobs,
  so the level never changes while a job runs.
* **Failures:** a failed step undoes what was set, keeps the boot level and
  disables the policy until the driver is reloaded; the submit still runs.
  If the PMP is not running the submit runs at the boot level and nothing
  is written. A wedged engine keeps its level until the restart.
* **Device tree:** the clock-control window (reg `dvfs`, 16 KiB at
  `0x285868000`) and the PMP report entry `report@a` (power domain `perf`)
  are added to the J314c tree by kernel patch 0074, which also enables
  `report@a` (it registers powered off). Without them the policy is
  unavailable and the driver behaves as 0.5.14.4. The driver now accepts a
  sixth power domain only if it is named `perf`; drivers before 0.5.14.5
  reject a tree with six, so update the driver before the tree. On the
  laptop the tree comes from the boot loader's stage 2, not from the
  kernel package (see above).

**Measured (2026-12-05, J314c, private lab kernel with the same policy
code; the proposed tree was applied to the live tree before binding).**
Recognizer and detector programs of the face pipeline, outputs compared
byte for byte with the boot-level outputs on every call; v2 lag-robust
energy (SMC total system power, 4 s tail), mJ per call.

Back-to-back calls, three rotated rounds:

| Model, mode | p50 / p95 ms | Device ms | Gross | Above idle |
|---|---|---:|---:|---:|
| Recognizer, boot level | 15.6 / 17.7 | 11.90 | 136 | 60 |
| Recognizer, fixed level 5 | 11.2 / 11.8 | 7.22 | 128 | 75 |
| Recognizer, policy | 10.9 / 11.8 | 7.22 | 128 | 75 |
| Detector, boot level | 24.6 / 28.0 | 19.90 | 200 | 78 |
| Detector, fixed level 5 | 14.2 / 15.7 | 9.77 | 163 | 95 |
| Detector, policy | 13.8 / 15.3 | 9.77 | 163 | 96 |

Recognizer calls separated by idle gaps (two rounds; the block includes
each call's gap, so energy per call includes what the level costs while
idle):

| Gap | Mode | p50 ms | Gross | Above idle | Raises per call |
|---:|---|---:|---:|---:|---:|
| 0.1 s | boot level | 19.6 | 598 | 41 | 0 |
| 0.1 s | policy, hold 50 ms | 21.2 | 652 | 103 | 1 |
| 0.1 s | policy, hold 250 ms | 14.9 | 667 | 148 | once |
| 0.1 s | fixed level 5 | 14.9 | 693 | 177 | once |
| 1 s | boot level | 19.6 | 4,771 | 300 | 0 |
| 1 s | policy, hold 50 ms | 21.1 | 4,767 | 208 | 1 |
| 1 s | policy, hold 2,000 ms | 14.9 | 5,401 | 977 | once |
| 1 s | fixed level 5 | 14.9 | 5,387 | 897 | once |
| 5 s | boot level | 19.8 | 22,647 | 281 | 0 |
| 5 s | policy, hold 50 ms | 21.2 | 22,521 | 61 | 1 |
| 5 s | policy, hold 250 / 2,000 ms | 21.4 / 21.3 | 22,781 / 23,993 | 554 / 1,775 | 1 |
| 5 s | fixed level 5 | 15.0 | 25,956 | 3,392 | once |

Idle, 60 s means, two rotated rounds: never raised 4.39 W; after a burst,
once the hold and autosuspend expired, 4.44 W; engine powered at the boot
level 4.49 W; level 5 held with the engine powered 5.12 W. Holding the
level costs about 0.6 W over the powered engine, and release returns the
machine to the never-raised idle. Above-idle energy at single-call gaps
of 5 s is within the run-to-run spread (about ±0.3 J per call).

* A raise takes about 6 ms and a release about 6 ms (maxima 9.4 and
  10.0 ms). Raising per call therefore costs the recognizer about 1.5 ms
  more than the boot level (21.2 vs 19.6 ms): the level is only worth it
  when jobs follow each other within the hold.
* Holding the level through idle gaps costs more energy than it saves. The
  default hold is therefore short (50 ms): it bridges back-to-back jobs and
  the detector's two submissions per call, not gaps between requests.
* With back-to-back work the policy gives fixed level 5's latency and
  gross energy (recognizer −30 % p50, −6 % gross; detector −44 % p50,
  −19 % gross) at about 24 % more energy above idle per call.
* Stress: 2,633 raise/release cycles (recognizer, hold 20 ms) and 1,096
  (detector, hold 250 ms, 2,230 calls) with every output exact, no wedge,
  no DART fault and no policy error.

Not tested: the tree booted from the boot loader (the lab applied the
same properties at run time), other levels than 5, and concurrent
clients. Out of scope: system sleep with a level held. The primary use is
a server that does not sleep; the suspend path releases the level, but no
sleep/wake cycle was run with it.

## M1 Pro and the sustained-busy policy (0.5.14.8)

**Per-SoC values.** The window, ANE0's DVFS slot and the ANE_SYS report
entry now come from a per-SoC table. The M1 Pro (T6000) row has the
M1 Max's values, checked rather than assumed: Apple's J314s and J314c
DeviceTrees (macOS 13.5) have the same engine node, the clock-control
window as the power manager's `reg[39]` at `0x285868000` and `ANE_SYS`
as power-manager device 11 with PMP notification (report entry `0xa`);
the PMP tables that m1n1 copies into both machines' pmp node have a
byte-identical `ANE0` record in DVFS slot 4 and the same `SOC0_ANE_SYS`
DVFS domain. At probe the driver also checks that the slot holds `ANE0`
in the running machine's own table.

**Driver-supplied resources (`perf_fixup=1`).** The J314s tree that m1n1
passes on has neither the `dvfs` window nor the `perf` domain, and its
`report@a` is disabled and has no phandle (kernel patch 0075 adds only
the engine). With `perf_fixup=1`, and only when the tree describes
neither, the driver:

* enables `report@a` with an OF changeset; the platform bus creates the
  entry's device and pmp-report registers its domain, powered off (the
  same path the encoder's `report@10` takes at run time);
* puts a device of its own (`perf.N` below the engine) in that domain
  with `of_genpd_add_device()` and links the engine to the entry's
  device;
* maps the window from the table, non-posted.

Nothing is reported to the PMP and no register is written until a level
is raised. The entry stays enabled, powered off, until restart:
disabling it again would remove a domain provider that pmp-report does
not unregister. A tree that describes the resources (J314c with 0074) is
used as before, and `perf_state` says which (`source tree` or `fixup`).

**Sustained-busy policy.** `perf_sustain_ms` (default 0) and
`perf_window_ms` (default 1000, 10-60000), module parameters and sysfs
files. With a sustain set, a submit raises the level only once the
engine has been busy that long within the window; until then it runs at
the boot level and `perf_state` counts it as `deferred`. The busy time is
the driver's own accounting, the submit-to-completion interval that
`ane_stats` and fdinfo count, kept in ten buckets of a tenth of the
window each (a job counts where it completed). The release is unchanged:
`perf_hold_ms` after the last job. The sustain may be at most nine
tenths of the window. Last close and system sleep also start a new
window. With `perf_sustain_ms=0` the policy is 0.5.14.5's busy-queue
policy.

**Measured on the M1 Max (J314c, 2026-12-10, one lab boot of the 7.3.7
lab kernel whose early overlay describes the resources; face pipeline
programs, outputs compared byte for byte on every call; v2 energy, mJ per
call; three rotated rounds unless noted).** 0.5.14.8 against 0.5.14.7 in
the same boot, back-to-back calls:

| Model, mode | p50 ms 0.5.14.7 / 0.5.14.8 | Device ms | Above idle 0.5.14.7 / 0.5.14.8 |
|---|---|---:|---|
| Recognizer, boot level | 16.75 / 17.10 | 11.90 | 57 / 54 |
| Recognizer, fixed level 5 | 11.65 / 11.63 | 7.22 | 69 / 69 |
| Recognizer, busy-queue (hold 50 ms) | 11.38 / 11.63 | 7.22 | 76 / 68 |
| Detector, boot level | 26.41 / 26.84 | 19.9 | 64 / 71 |
| Detector, fixed level 5 | 15.00 / 15.28 | 9.77 | 89 / 87 |
| Detector, busy-queue (hold 50 ms) | 14.68 / 14.70 | 9.77 | 88 / 87 |

The differences are within the run-to-run spread (the first runs of the
boot were still settling). Sustained-busy policy, back-to-back calls: with
`perf_sustain_ms` 100 the first 9 recognizer calls run at the boot level,
with 300 the first 26; after that it matches the busy-queue policy
(recognizer p50 11.6 ms, 72 mJ above idle; detector 14.6-14.8 ms, 93 mJ).
Bursts of 3 recognizer (2 detector) calls every 2 s: the busy-queue policy
raises for every burst (p50 14.9 / 22.3 ms, the first call of a burst
21.4 / 25.7 ms), the sustained policy (100 ms) never raises (19.6 / 29.5 ms,
the boot level's numbers); energy per call is within the noise at these
gaps. Stress: 3,070 raise/release cycles with the sustained policy and
3,074 through the driver-supplied resources (a lab build that takes that
path even though the tree describes them; it also matched the tree path's
latency and device time), every output exact, raise at most 8.8 ms,
release at most 12.0 ms, no wedge, DART fault or kernel warning.

**Measured on the M1 Pro (J314s, 2026-12-10, 7.3.7 plus4, firmware tree
plus 0075, `perf_fixup=1`).** First raise: clock control on, command
`0x80000055`, release `0x80000000`, about 5.5 ms each way, the same as on
the M1 Max. Kit runs, 20 s each, outputs exact:

| Program | p50 ms boot level | p50 ms level 5 | device ms per job |
|---|---:|---:|---|
| Recognizer (v10s) | 10.45 | 4.64 | 8.97 -> 3.55 |
| Detector (fullsci, two jobs per call) | 23.59 | 8.13 | 10.1 -> 3.2 |

On this engine level 5 takes 2.3-3 times less device time, more than on
the M1 Max (1.6-2 times). Through a machine-learning service on the same
laptop, public inputs, 24 sequential CLIP image calls (130 jobs each) or
48 face calls per block, three rotated rounds; incremental system energy
per image (SMC total system power above the block's idle):

| Workload, mode | p50 s | ANE ms per image | J per image above idle | J per image gross |
|---|---:|---:|---:|---:|
| CLIP, boot level | 2.41 | 917 | 8.4 | 23.7 |
| CLIP, busy-queue, hold 250 ms | 1.55 | 337 | 9.4 | 19.9 |
| CLIP, sustained 300 ms of 1 s, hold 250 ms | 1.56 | 345 | 9.5 | 20.0 |
| CLIP, fixed level 5 | 1.52 | 337 | 9.3 | 19.9 |
| Faces, boot level | 0.065 | 36 | 0.64 | 1.52 |
| Faces, busy-queue, hold 50 ms | 0.035 | 12 | 0.45 | 1.11 |
| Faces, sustained 300 ms of 1 s, hold 250 ms | 0.039 | 16 | 0.48 | 1.22 |

CLIP's host-side work (attention and activations on the CPU) limits the
end-to-end gain to 36 %; above idle it costs about 1 J (12 %) more per
image, and less in total. Face calls get faster and use less energy above
idle as well. Sporadic calls (two rounds): one face call every 3 s takes
0.104 s at the boot level, 0.083 s with the busy-queue policy (a raise and
release per call) and 0.098 s with the sustained policy (never raised);
one CLIP image every 5 s takes 2.50 s, 1.61 s and 1.91 s (the sustained
policy raises about 45 jobs into each image). Energy at these gaps is
within the noise (about ±3 J per CLIP image). The hardware video encoder's
1080p encode time did not change with the engine's level held (7.0-7.3 vs
6.9-7.6 ms per frame, same output), and the camera detector's inference time
stayed at 23-28 ms throughout.

On that laptop the setting chosen is `perf_fixup=1 perf_level=5
perf_sustain_ms=300 perf_window_ms=1000 perf_hold_ms=250`: backlogs get
level 5 with one raise each, single face calls stay at the boot level (see
the [decision](decisions/261210-140000-01-ane-perf-t6000.md)).

## Completion wait (0.5.14.9)

A submit waits in the ioctl until both terminal events have been read and the
task manager is idle. Up to 0.5.14.8 it polled for them with a 1 µs sleep: on
the M1 Max at the boot level about 5.3 ms of CPU time and 1,780 wakeups in a
16 ms detector job. `tm_wait` selects the wait. It is a module parameter that
can be written at run time and is read once per job:

| `tm_wait` | Between looks at the event lines |
|---|---|
| `0` (default) | a 1 µs sleep, the code of 0.5.14.8 |
| `1` | one sleep to shortly before the program's usual end, then steps of 1/256 of that time, at most `tm_poll_max_us` (default 50) |

What counts as completion is the same in every mode: the events and the idle
bit decide, never the clock. So are the deadline
(`tm_timeout_ms`, with a last look after it) and the wedge after a failure.

* **Learning.** The usual time is kept for 16 programs, told apart by command
  and bootstrap buffer, task count and the level the driver has raised, so a
  raise does not disturb it. The first look comes 1/64 of the time, four mean
  deviations or 30 µs early, whichever is most. A program seen for the first
  time is polled in steps of 1/32 of the time spent so far. A run that ends
  much earlier than usual is noticed late once, by at most the old time; the
  shorter time is used from then on. Programs under 100 µs get no planned sleep.
* **When the engine finished.** The terminal event carries a timestamp that
  counts at 24 MHz (24.0001 MHz over 256 stored jobs, with the job's end within
  a few µs of it). The driver takes it as the low half of the CPU's counter if
  that puts the end between push and now; otherwise it counts
  `clock_mismatch` and learns from its own clock. `busy_ns`, the timeline and
  fdinfo still run from submit to the moment the driver noticed, so a late look
  is included in them.
* **Long sleeps and the event lines.** A line keeps its newest entries, and the
  terminal event is always the newest, so a program that requests an event per
  task can fill both lines during a sleep and still completes.
* **CPU clock.** The long sleep counts as a wait for I/O. Without that the
  frequency governor sees an idle task and runs the client's own work between
  two jobs at the lowest clock; the 1 µs poll had hidden this by keeping the
  CPU busy. `%iowait` and the I/O pressure figures (`/proc/pressure/io`)
  therefore rise while the engine works. That is not disk traffic.
* **No interrupt.** The device tree gives the engine one interrupt, separate from
  the DARTs' fault interrupt. A test build that slept until it came never got
  one: the line was open at the end of 32 jobs (one-task jobs and the
  recognizer, M1 Max) and stayed silent every time. The driver leaves it alone.
  The line probably belongs to the processor inside the engine, whose firmware
  Linux does not run.

`tm_wait_state` in the device's sysfs directory has counters since probe over
both modes, so compare two readings: jobs, looks, sleeps, events, jobs that
ended during the long sleep (`blind`), and how long after the engine's end the
driver noticed (`late_ns`, and jobs per range in `late_us_5_20` and the like).

`tests/apple-ane/run.sh` runs the sleep plan on simulated jobs, and the
driver's own wait loop on a simulated engine.

### Measured

One M1 Max (J314c, 7.3.7 lab kernel, `schedutil`), 2026-12-18. Back-to-back
calls, 16 s blocks, four rotated rounds; mode 0 ran twice per round as a
control. Medians over the blocks, per call. A detector call is two jobs, a
recognizer call one. CPU time and wakeups are those of the calling thread.
Every output was compared byte for byte with the reference.

| Program, level | `tm_wait` | p50 / p99 ms | CPU ms: kernel + client | Wakeups | Energy above idle / gross, mJ |
|---|---|---:|---:|---:|---:|
| Detector, boot level | 0 | 25.99 / 26.16 | 4.93 + 6.87 | 1,355 | 56.7 / 169.5 |
| | 0 (control) | 25.80 / 26.15 | 5.05 + 6.55 | 1,446 | 59.4 / 170.2 |
| | 1 | 23.75 / 25.31 | 0.24 + 4.63 | 7 | 48.3 / 151.9 |
| Detector, level 5 | 0 | 10.92 / 14.03 | 2.34 + 3.51 | 946 | 70.6 / 119.0 |
| | 0 (control) | 11.24 / 13.99 | 2.28 + 3.66 | 916 | 70.7 / 120.4 |
| | 1 | 12.93 / 14.27 | 0.19 + 5.69 | 5 | 66.9 / 124.0 |
| Recognizer, boot level | 0 | 10.70 / 10.77 | 2.06 + 1.33 | 686 | 29.4 / 74.9 |
| | 0 (control) | 10.70 / 10.77 | 2.07 + 1.33 | 686 | 29.0 / 74.7 |
| | 1 | 10.66 / 10.74 | 0.15 + 1.25 | 3 | 26.0 / 70.4 |
| Recognizer, level 5 | 0 | 5.26 / 5.34 | 0.84 + 1.50 | 277 | 35.1 / 58.1 |
| | 0 (control) | 5.26 / 5.34 | 0.85 + 1.48 | 277 | 35.7 / 58.2 |
| | 1 | 5.28 / 5.34 | 0.14 + 1.52 | 2 | 33.9 / 56.2 |

* Kernel CPU time falls by 83-95 % and wakeups by more than 99 % everywhere.
* Energy above idle falls in every round and case: by about 2 to 10 mJ per call on average.
* **The detector gets slower at level 5:** p50 +1.9 ms (+17 %) and gross energy
  +4 mJ (+4 %) in every round. Its own CPU work between and after the jobs
  still runs at a lower clock than with the poll, so total CPU time does not
  fall either. With the CPU clocks pinned to their maximum the difference at
  level 5 is 0.02 ms and client time no longer rises. At the boot level the
  pinned poll is 0.5 ms faster (20.1 against 20.6 ms).
* The detector's p50 at the boot level is bistable with the poll (24.0 or
  26.0 ms, depending on where the governor settles), so the gain there is
  between 0.3 and 2.3 ms.
* Without the I/O-wait mark the detector was slower still: p50 26.01 ms at the
  boot level and 14.27 ms at level 5.
* One-task jobs (50,000 per run, nine runs each) took 38.5-39.9 µs with
  `tm_wait=1` and 45.4-46.5 µs with 0; 0.5.14.8 took 45.3-47.2 µs.
* The driver noticed the end 18-28 µs after the engine finished, against
  6-13 µs with the poll.
* A 2,339-task program that requests an event from every task takes 87.9 ms
  instead of 84.7 ms: up to 2,048 queued events are then read at the end.
  Programs that request only the terminal event are not affected.

So the default stays 0. `tm_wait=1` suits work at the boot level and programs
with little CPU work around their jobs; at level 5 measure the whole workload
first. Data: [wait-blocks.csv](data/apple-ane/wait-blocks.csv) and, with and
without pinned CPU clocks, [wait-cpu-clock.csv](data/apple-ane/wait-cpu-clock.csv)
(`sleep` is `tm_wait=1`, `sleep-no-iowait` the variant without the mark).

Soak with `tm_wait=1`, every output exact: 74,302 detector calls (148,604 jobs)
in 30 minutes at the boot level, and 10,265 recognizer calls in 10 minutes with
random gaps and the level policy (5,286 raises and releases). Closing the
device or killing the client during a job (one close and five kills per mode)
left the engine usable, and the client's fdinfo time equalled the device's to
the nanosecond. A program longer than the deadline ended in `-ETIMEDOUT` after
1.000 s with `tm_wait=1`; the next job was refused and the module stayed
pinned. No DART fault in any run.

Not tested: any other machine (the M1 Pro included), the performance level's
sustained policy together with `tm_wait=1`, system sleep.

## Per-client usage (fdinfo, 0.5.14.7)

The driver implements the DRM client usage stats
(`Documentation/gpu/drm-usage-stats.rst`). Each open file of
`/dev/accel/accel0` shows them in `/proc/<pid>/fdinfo/<fd>`:

```
drm-driver:	ane
drm-client-id:	47
drm-engine-ane:	25240721551 ns
ane-jobs:	2807
drm-total-memory:	48592 KiB
drm-shared-memory:	0
drm-resident-memory:	48592 KiB
```

* **drm-engine-ane** is the time the engine spent on this client's
  submissions: for each job, from the moment it is handed to the engine
  to its completion, the same window the device's `ane_stats` `busy_ns`
  counts. A job in flight is included up to the moment of reading, so
  the value advances during a long job and never goes backwards. The
  engine runs one job at a time and admits one open file at a time, so
  the clients' totals add up to `busy_ns`.
* **ane-jobs** (driver-specific key) counts the client's completed
  submissions, failed ones included, like `ane_stats` `jobs`.
* **Memory** comes from the DRM helper over the client's buffer handles.
  Buffers are pinned from creation to release, so resident equals total.
  There are no fences, so `drm-active-memory` is not printed.
* No `drm-cycles-ane` or `drm-maxfreq-ane`: the driver has no engine
  cycle counter. `drm-client-name` does not appear because the ioctl
  filter admits only `DRM_IOCTL_VERSION` from the core set.
* `stats=0` leaves out the engine keys. The memory keys remain.

**Cost and lifetime.** The submit path, which already holds the job
lock, writes the per-file counters under a sequence count: no new lock
and no allocation per job. Readers never take the job lock; they retry
if a completion lands mid-read. The file cannot be released while one
of its ioctls is running, so a job in flight always accounts to a live
file, including when another thread closes the descriptor or the process
is killed. The [fdinfo decision](decisions/261209-122000-01-ane-fdinfo.md)
lists the alternatives that were rejected.

**Measured (2026-12-09, J314c, 7.3.7 lab kernel with the release DT,
boot level).** Face kits from the H13 compiler, every output compared
byte for byte with the kit's gate output.

| Check | Result |
|---|---|
| Per-client time vs `ane_stats` | Four clients in sequence (recognizer, two detectors, recognizer; 4,683 jobs, 43.83 s busy): sum of `drm-engine-ane` equal to the `busy_ns` delta to the nanosecond; `ane-jobs` equal to the `jobs` delta |
| Separate clients | Each open file a new `drm-client-id`; a second open while one is held gets `EBUSY`. A forked child using the inherited file shows the same id and counters as its parent, so tools count it once |
| Readers | 356,391 reads of one client's fdinfo in 3 s during jobs: never decreased, longest gap between reads 0.09 ms (a recognizer job takes about 9 ms) |
| Close with a job in flight | Six runs closing the descriptor from another thread during a call, and one `SIGKILL` during jobs with the reader running: no warning, no wedge, zero DART faults, six exact jobs afterwards |
| Latency, recognizer (v10s) p50 | 0.5.14.6: 10.701 / 10.699 ms; 0.5.14.7: 10.702 / 10.701 ms (two alternating 30 s rounds, about 2,808 calls each) |
| Latency, detector (d10b7p) p50 | 0.5.14.6: 24.09 / 24.06 ms; 0.5.14.7: 24.02 / 24.04 ms |
| 50,000 one-task jobs (`ane-run`) | 0.5.14.6: 46.6 / 46.8 µs per job; 0.5.14.7: 44.7 / 45.8 µs |

The difference is within the run-to-run spread.

**Monitors.** A tool must look at accel nodes (character major 261) to
see this. `nvtop` 3.4.0 counts only DRM nodes (major 226) and has a
backend per known driver, with none for `ane` (or for the Asahi GPU): it
prints "No GPU to monitor." on this machine with or without an ANE
client. `gputop` from igt-gpu-tools 2.4 is generic but also scans only
major 226 (`is_drm_fd` in `lib/igt_drm_clients.c`) and reports no clients.
A reader that also scans major 261 and groups by `drm-client-id` showed
each client with its engine utilisation (73–85 % for back-to-back face
calls) and memory.

## SID 15 and provenance

On the private test kernel, each multiply or add produced one middle-bank
SID 15 fault at IOVA `0x7f100000`. Giving it SID 0's root changed
`NO_TTBR` to `NO_PMD`. One 16 KiB RW page cleared the fault: all 12 jobs
were exact, and neither the pattern nor zero fill changed after any job.
The known fault direction bit indicated a read; width and purpose remain
unknown. The package reserves the address in `drm_mm` and backs it with a
private zeroed page in the ANE domain; it exposes no debug page interface.

See [DT interface facts and sources](ane-device-tree.md). Public
[m1n1 ANE code](https://github.com/AsahiLinux/m1n1/blob/c15429e2f54589f38f1028632b3363390c13c0df/proxyclient/m1n1/fw/ane.py)
and [eiln/ane](https://github.com/eiln/ane/blob/0dcea9976fae0b500a236a62fca69cd4d39f0809/ane/src/ane_drv.c)
support a shared first translation root on the three banks; neither
specifies this read target. The bank/engine register windows and IRQs were
cross-checked against J314c interface descriptions; the narrow engine
window/SET hierarchy follow the credited H13 port. The IOVA comes from
hardware fault reports. No firmware or restore-tree data is shipped.

## Qualification on the release-derived tree

The one-shot kernel incorporated a lab-only overlay generated from the
compiled J314c release DTB. An independent dump of the live tree compared
equal for the engine, all three DARTs, the six SET/BASE controllers and
PMGR range, with references resolved by path. The CPU-domain phandle and
SID assignments resolved correctly. The overlay is not shipped.

* Built `apple-ane/0.5.14.3` from the binary RPM with DKMS for the trial
  kernel. The device-absent control failed to find the accelerator.
* All three DART gates admitted the four intended streams. Six multiply/add
  jobs matched all 64 output words and padding. The sustained phase added
  **377,846 jobs**, including warmup and latency sampling; the timed 18 s
  block alone ran 188,592 two-job inferences.
* `pm_test=platform` passed before and after loading the driver. The latter
  restored all four streams; another six jobs matched exactly. The shared
  fault IRQ count was still zero at 377,858 completions. Hardware Vulkan
  then passed 3,291 timed inferences. AVD firmware and an AVE endpoint
  were absent on the baseline as well.
* Same-boot module-file A/B/B/A, no client or companion loaded: 80 SMC
  samples over 20 s per block. Absent 7.816/7.919 W, installed but disabled
  7.995/7.800 W. The two means differ by **+0.030 W**; the block spread
  is larger. This measures the DKMS payload being discoverable vs absent,
  not powered-on ANE idle.
* `platform` exercises late suspend, noirq power transitions and early
  resume but returns before entering the s2idle loop. The only RTC lacks
  an alarm. Real wake needs a separate attended or independently wakeable test.

### Previous controls

| Test | Result |
|---|---|
| Build from plus8 sources with the plus7 16K config and trial watchdog | Kernel, modules and DTBs built. Rebuilt binary RPM from SRPM; DKMS installed `apple-ane/0.5.14.2` into the matching module tree. |
| Compiled J314c base tree | CPU-domain phandle resolves; all four stream specifiers, dedicated masks, six SET/BASE nodes and PMGR size verified. Other boards do not enable the engine. |
| Normal one-shot, packaged form | No early tree injection. Modules absent by default. Installed DTB correct, but inherited DT had no ANE, no middle DART or CPU-domain phandle, and PMGR size `0x4000`. Default and `enable=1` requests both returned `ENODEV`. **0 ANE jobs; no gate or sustained-run result.** |
| Other devices on packaged boot | Hardware Vulkan passed 3,282 checked affine inferences in the timed block. AVD lacked firmware, as on the default boot; no AVE endpoint, only the ISP camera video node. Codec functionality was not qualified. |
| Disabled idle | 80 SMC samples over 20 s per boot: 5.10 W before, 8.02 W packaged, 8.22 W after return. Different kernels/uptime, and the live tree lacked the feature. These readings do **not** establish unchanged idle power with the feature present. |
| Earlier private plus7 trial only | 503,052 completions with zero fault IRQs; 102.4/106.8 µs ANE p50/p95 on a resident 64-feature fp16 affine layer. See [lab measurements](apple-ane-lab.md). |

T6002 needs dual-die domain and stream validation; T8103 and T8112 need
their own engine/power contracts and model tests. Other T6001 boards are
not enabled until tested. This is a downstream experiment; no submission
to Asahi Linux or mainline has been made.
