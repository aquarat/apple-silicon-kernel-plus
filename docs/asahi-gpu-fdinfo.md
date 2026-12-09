# asahi: GPU usage per client in fdinfo

Kernel patches `0060-rust-drm-Let-drivers-print-client-usage-statistics-i.patch`,
`0061-rust-drm-gem-shmem-Report-residency-to-fdinfo-memory.patch` and
`0062-drm-asahi-Report-per-client-engine-time-and-memory-i.patch`, first in
7.3.7 `plus4`.

| | |
|---|---|
| package | `kernel` (`asahi.ko` in `kernel-16k-modules`, the Rust DRM core in the kernel image) |
| default | **on** |
| switch | `asahi.engine_stats=0` on the kernel command line: no extra firmware ops, engine keys stay 0 |
| hardware | every GPU the `asahi` driver binds; tested on M2 (t8112, G14G) only, not yet on M1 (G13G) or M1 Pro/Max/Ultra (G13S/C/D) |

## What it does

GPU monitors (nvtop, gputop, qmassa, our `apple-silicon-top`) read per-process
GPU use from `/proc/<pid>/fdinfo/<fd>` of an open DRM file, using the keys in
the kernel's `Documentation/gpu/drm-usage-stats.rst`. With these patches an
asahi client shows:

```
drm-driver:	asahi
drm-client-id:	59
drm-engine-vertex:	1314626696 ns
drm-engine-fragment:	2486887405 ns
drm-engine-compute:	0 ns
drm-total-memory:	9136 KiB
drm-shared-memory:	0
drm-resident-memory:	9136 KiB
```

(a Vulkan render loop on an M2, 4 s after it started)

(`drm-driver` and `drm-client-id` come from the DRM core; the Asahi tree has
printed them since its 7.3.7 base, which wired `drm_show_fdinfo()` into the
Rust DRM file operations.)

| key | meaning |
|---|---|
| `drm-engine-vertex` | vertex processing and tiling of render commands (the firmware's TA pipe) |
| `drm-engine-fragment` | fragment processing of render commands (the 3D pipe) |
| `drm-engine-compute` | compute commands (the CDM pipe); blits Mesa runs as compute are here |
| `drm-total-memory`, `drm-shared-memory`, `drm-resident-memory` | GEM objects the client holds handles to (`drm_show_memory_stats()`) |

Engine values are nanoseconds and only grow. A monitor turns two samples into
utilisation: (Δ ns) / (Δ wall ns), per engine. Files shared between processes
(inherited or passed descriptors) have the same `drm-client-id`; count each id
once.

## Where the time comes from

Every vertex, fragment and compute command the driver builds has a
kernel-owned timestamp object, and its firmware micro-sequence can contain
`Timestamp` ops: one after the stage's `Start` op and one after its
`WaitForIdle`. The firmware writes the start and end stamps into that object
(and into the user's buffer, for Vulkan timestamp queries). Until now the
driver added those ops only when user space asked for timestamps. With
`engine_stats` on (the default) it always adds them, and the completion
callback of each command that finished without error adds `end - start` to
the file's counter for that engine.

- **Unit:** the internal stamps count the GPU timer (`base_clock_hz`,
  24 MHz on every supported SoC), and the driver converts them to ns. (The
  driver tells user space its *user* timestamps are in ns,
  `command_timestamp_frequency_hz` = 1 GHz; the first lab build took the
  internal ones as ns too and a saturated compute queue read 0.0235 of wall
  time, which is 0.98 at 24 MHz.)
- **Envelope, not occupancy:** the interval includes time the stage was
  preempted or stalled between its two ops. Overlapping commands on one
  engine are summed, not merged; if the firmware runs another client's work
  on the same engine inside a stage's window, both are charged for it.
  Vertex and fragment work of different commands overlap, so their sum can
  exceed wall time.
- **At completion:** a command is charged when it completes, so a long
  command appears all at once, and a sample taken while it runs shows less.
- **Failed commands** (faults, timeouts, killed contexts) are not charged.
- `drm-cycles-*` and `drm-maxfreq-*` are not reported: the stamps count
  time, not GPU clock cycles.
- `drm-active-memory` does not appear: the helper reports it from fences in
  the objects' reservation objects, and asahi (explicit sync) adds none.

The two ops are the ones the driver used for every command that came with a
result buffer, before the user-timestamp interface replaced result buffers
(Asahi commit `595b31d04760`, "Plumb through UserTimestamps ->
TimestampPointers": `if has_result || user_timestamps.any()`).

## Cost

- Submission: two more 64-byte micro-sequence ops per stage; no new locks,
  no new allocations (the timestamp object existed already).
- Completion: two loads from the timestamp object and one relaxed atomic add
  per stage.
- fdinfo read: three loads, plus the handle-table walk of
  `drm_show_memory_stats()` under the file's spinlock.

Measured on the M2 below.

## The Rust side

The Rust DRM abstraction had no driver hook for fdinfo (`drm_driver.show_fdinfo`
was always `NULL`). 0060 adds `DriverFile::show_fdinfo(&self, &mut Fdinfo)`
with an empty default, and installs a `show_fdinfo` callback for every Rust
DRM driver that calls it. `Fdinfo` prints formatted text (`drm_printf()` with
`%pA`), `drm-engine-<name>` lines, and the memory keys
(`drm_show_memory_stats()`). Drivers that don't implement it print nothing new.

0061 gives the Rust shmem object vtable a `status` callback (resident while the
object has pages or was imported, as panfrost and panthor do), without which
`drm_show_memory_stats()` never prints `drm-resident-memory`. The callback
returns `enum drm_gem_object_status` through an indirect call, so the enum is a
bindgen newtype with its CFI encoding, like the other such enums in
`rust/bindgen_parameters`.

## Prior work

Checked 2026-12-09 in public trees only:

- **Asahi (`AsahiLinux/linux`, `asahi-wip` and `bits/210-gpu`):** no engine or
  memory statistics in `drivers/gpu/drm/asahi`. The Rust DRM file operations
  gained `drm_show_fdinfo` (identity keys only) in "rust: drm: enable standard
  fdinfo for Rust drivers" (Rust-for-Linux issue 1266); 7.3.7's base has it.
- **Mainline (7.4-rc6) and the Tyr/Nova drivers:** `show_fdinfo` in the Rust
  `drm_driver` vtable is still `None`; no Rust fdinfo statistics.
- **Other downstream trees:** `aurora-silicon/linux` pull request 643
  (October 2026) adds a per-file engine-time ledger to its fork of the driver
  (with its own G15-G17 backends) and also enables the timestamp ops on
  G13/G14, converting the stamps at the 24 MHz timer rate (which the
  measurement here confirms); it was not hardware-tested there, and that
  tree has diverged too far to carry. These patches are written against the
  Asahi 7.3.7 tree.

## Tests (M2 Mac mini, t8112 / G14G, 2026-12-09)

Lab kernel `7.3.7-900.asahiwip.plus3gfd2` (`plus3` + these patches),
booted once as a one-shot entry; baseline is `plus2` on the same machine.
The load is a small headless Vulkan program (Mesa 26.2.6 Honeykrisp): an
ALU-heavy compute dispatch, or an offscreen 1024x1024 render pass of 4096
quads with an ALU-heavy fragment shader, submitted and waited on in a loop,
busy for a set fraction of each 100 ms. "host" below is the program's own
sum of submit-to-fence times; fdinfo is read once a second from `/proc`.

**Accuracy (20 s per run):**

| load | wall | host submit→fence | fdinfo | fdinfo / host | per-second utilisation |
|---|---|---|---|---|---|
| compute, 100 % | 20.00 s | 19.98 s | compute 19.61 s | 0.98 | 0.97-0.98 |
| compute, 50 % | 20.04 s | 11.18 s | compute 10.94 s | 0.98 | 0.54-0.57 |
| compute, 20 % | 20.05 s | 6.09 s | compute 5.95 s | 0.98 | 0.29-0.32 |
| render, 100 % | 20.00 s | 19.95 s | vertex 6.57 s + fragment 12.52 s | 0.96 | fragment 0.62, vertex 0.33 |
| render, 50 % | 20.06 s | 10.85 s | vertex 3.64 s + fragment 6.68 s | 0.95 | fragment 0.33 |
| idle open file | 5 s | 0 | 0 | | 0 |

The few percent below the host time is the submission and completion path
outside the firmware's window. Engines that the load does not use stay at 0.

**Two processes at once** (15 s, compute in one, render in the other): the
compute process got compute 14.70 s and nothing else; the render process got
fragment 14.33 s and vertex 0.46 s and no compute. (Compute and fragment run
side by side on the GPU, so both read close to 100 %.) Mesa opens two DRM
files per Vulkan device; the second carries the work.

**Robustness:** 20 processes SIGKILLed with commands in flight: no warnings
from the new code; the driver's existing teardown path logged GPU timeouts
and recovered, as it does on `plus2` (10 on the lab kernel, 11 on `plus2`
with the same test). Soaks: 10 min (28 alternating compute/render runs, an
earlier build) and 5 min (14 runs): counters monotonic, no GPU timeouts,
oops or warnings.

**Cost (submissions per second, mean of 3 runs of 10 s):**

| load | `plus2` boot 1 | `plus2` boot 2 | lab kernel | change |
|---|---|---|---|---|
| one tiny compute dispatch per submission | 2506 | 2466 | 2489 | none beyond boot-to-boot spread |
| one tiny draw per submission | 3754 | 3811 | 3679 | -2 % to -3.5 % (about 8 µs per submission) |
| compute, 16 large dispatches per submission | 37.71 | 37.71 | 37.72 | none |
| render, 256 instances per submission | 134.61 | 134.83 | 134.38 | -0.2 % to -0.3 % |

The cost shows only when every submission is a single tiny draw: four more
firmware ops per render command (two per stage). Real frames and compute
jobs don't notice it.

**nvtop:** Fedora's nvtop 3.4.0 says "No GPU to monitor" with or without
these keys: it has backends for named drivers only (amdgpu, i915, panfrost,
panthor and others), none for asahi. A generic fdinfo reader (any
`drm-engine-*`, deduplicated by `drm-client-id`) shows them; gputop and
qmassa read the same standard keys but were not tried.
