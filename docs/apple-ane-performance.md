# apple-ane: measurements and charts

What the `apple-ane` driver's last two changes do, measured: the fix for the
intermittent `-EIO` (0.5.14.4) and the optional busy-queue performance level
(0.5.14.5). The last section lists what has been tested on which machine.
Design and installation are in [apple-ane.md](apple-ane.md).

Every chart is drawn by [`scripts/apple-ane-charts.py`](../scripts/apple-ane-charts.py)
from the CSV files in [data/apple-ane/](data/apple-ane/); nothing in a chart is
typed in by hand. [Reproducing the charts](#reproducing-the-charts) gives the
command.

## How it was measured

* **Machine:** MacBook Pro 14-inch (M1 Max, T6001, board J314c), Fedora Asahi
  with 16 KiB-page kernels. Unless a row says otherwise, the runs used private
  test kernels carrying this repository's ANE patches and a test build of the
  driver with the same code; the release kernels are covered in
  [the last section](#what-was-tested-on-which-machine).
* **Workloads:** the recognizer and detector programs of a face pipeline,
  built by our own compiler. The `-EIO` runs used an early build of the
  recognizer (2,339 hardware tasks, about 85 ms per call at the boot level);
  the performance-level runs used a later build (11.9 ms per call). Inputs
  are public test images. Every output was compared byte for byte with a
  stored reference, and the DART fault interrupt count was checked after
  every run.
* **Energy:** the machine's SMC "total system power" reading
  (`macsmc_hwmon`), sampled every 100 ms. The sensor publishes a 1 s average
  about 1 s late, so integrating only over the active block misses about
  half of the energy. Our estimate integrates over the block plus a 4 s
  tail and subtracts a baseline from a settled window before the block and
  a late window after it. *Above idle* is what the work adds to that
  baseline; *gross* adds the baseline back for the active time only. On
  synthetic step loads the estimate came within 2 % of the true energy.
  It is whole-machine power, so per-call energies of a few mJ are within
  noise.

## The intermittent `-EIO` (fixed in 0.5.14.4)

The task manager reports completions on two event lines. Each line is a
FIFO whose count stops rising at the line's depth: **64 on line 0 and 2,048
on line 1**, measured by delaying the driver's first poll. A full line 0
drops its oldest entries; the engine neither stalls nor flags an error, and
a job's terminal event is always its newest, so completion detection is not
affected.

Our compiler used to request a completion event from every task, so the
2,339-task recognizer posted 2,339 events per line per call. The driver
polls with a 1 µs sleep and treated any count above 64 as fatal. When the
polling thread ran about a millisecond late during the fast final layers,
line 1 held more than 64 events: the driver returned `-EIO`, pinned the
job's mappings and refused further work, while the engine finished the job
with the correct output.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="img/apple-ane-eio-queues-dark.svg">
  <img alt="Dot plot, log scale: line 0 never exceeds 64 and line 1 reaches 13, 310 and 2,048 events with the first poll delayed 20 ms, 50 ms and until after the job; the failing calls had 95 (no other load) and 113 (CPU contention) events on line 1; with the driver fix the soaks reached 112 and 175; with terminal events only both lines hold 1." src="img/apple-ane-eio-queues.svg" width="760">
</picture>

Two independent fixes; either one alone removes the failure, and both are
in place:

* **Driver (0.5.14.4):** accept a count up to each line's depth (64 and
  2,048), and when a completion does fail, log which check fired with the
  task-manager status and error words, both counts and the queue's NID.
* **Programs:** only the terminal task requests an event, so each call posts
  one event per line instead of 2,339. Outputs and device time are
  unchanged.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="img/apple-ane-eio-runs-dark.svg">
  <img alt="Calls per run, log scale: before the fix the run failed at call 1,269 with no other load and at call 1 with CPU contention; after it, 42,423 calls (driver fix, 60 min), 42,430 (program fix, 60 min), 26,991 (driver fix at level 5, 15 min) and 3,509 (program fix with CPU contention, 300 s), all with zero failures." src="img/apple-ane-eio-runs.svg" width="760">
</picture>

| Run (each stopped at its first failure) | Calls | Failures | Largest queue, line 0 / 1 |
|---|---:|---:|---|
| Limit 64, no other load | 1,269 | `-EIO` at call 1,269 (after 107.6 s) | 64 / 95 |
| Limit 64, CPU-bound process on the polling CPU | 1 | `-EIO` at call 1 | 64 / 113 |
| Test driver that drains instead of failing, same contention, 300 s | 3,501 | 0 | 64 / 2,048 |
| Program fix, limit 64, same contention, 300 s | 3,509 | 0 | 1 / 1 |
| Driver fix, 60 min | 42,423 | 0 | – / 112 |
| Program fix, limit 64, 60 min | 42,430 | 0 | 1 / 1 |
| Driver fix at level 5, 15 min | 26,991 | 0 | – / 175 |

Reproduction rate before the fix: every run failed, at the first call under
CPU contention and at call 1,269 without it. After it: no
failure in 112,420 soak calls (every output exact, no DART fault). In the
driver-fix soaks, 23 calls at the boot level and 16 at level 5 queued more
than 64 events on line 1; each of them would have been an `-EIO` before.
"–" means the run did not record line 0. Data:
[eio-runs.csv](data/apple-ane/eio-runs.csv),
[eio-queues.csv](data/apple-ane/eio-queues.csv).

## Busy-queue performance level (0.5.14.5, off by default)

With `perf_level=5` the driver raises the engine to level 5 when a job
arrives and no level is held, and releases it `perf_hold_ms` (default 50)
after the last job; `perf_state` reports the state, counts and timings.
[apple-ane.md](apple-ane.md#busy-queue-performance-level-05145-off-by-default)
describes the design. These runs used the policy code on a private test
kernel with the 0074 device-tree properties applied at run time.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="img/apple-ane-level-steady-dark.svg">
  <img alt="Back-to-back calls. Recognizer p50: 15.6 ms boot level, 11.2 fixed level 5, 10.9 policy; detector 24.6, 14.2, 13.8. Gross energy per call: recognizer 136, 128, 128 mJ; detector 200, 163, 163. Above idle: recognizer 61, 75, 75 mJ; detector 78, 95, 96." src="img/apple-ane-level-steady.svg" width="760">
</picture>

With back-to-back work the policy behaves like a fixed level 5: recognizer
p50 −30 % and gross energy −6 %, detector p50 −44 % and gross energy −19 %
compared with the boot level. Energy above idle rises by about 24 % per
call: the work finishes sooner at a higher power. Device time per call is
11.90 → 7.22 ms (recognizer) and 19.90 → 9.77 ms (detector).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="img/apple-ane-level-gaps-dark.svg">
  <img alt="Recognizer calls separated by gaps of 0.1, 1 and 5 s. p50: boot level 19.6, 19.6, 19.8 ms; fixed level 5 14.9, 14.9, 15.0; policy with 50 ms hold 21.2, 21.1, 21.2. Energy above idle per call including its gap: boot level 41, 300, 281 mJ; fixed level 5 177, 897, 3,392; policy 103, 208, 61." src="img/apple-ane-level-gaps.svg" width="760">
</picture>

Each block's energy per call includes the idle gap after the call, so it
shows what a held level costs while nothing runs. An isolated call pays
for a raise: about 6 ms, more than the 4.7 ms of device time level 5 saves,
so it is about 1.5 ms slower than at the boot level. A fixed level 5 keeps
the latency low but costs more the longer the gaps. The 50 ms hold bridges
back-to-back jobs and the detector's two submissions per call without
holding the level through gaps between requests. Longer holds (250 ms and
2 s, in the CSV) cost more above idle and only help when the gaps are
shorter than the hold. At 5 s gaps the run-to-run spread is about ±0.3 J
per call, so only the fixed level 5 and 2 s hold figures there stand out
from noise.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="img/apple-ane-idle-power-dark.svg">
  <img alt="Whole-machine idle power, 60 s means: never raised since boot 4.39 W; after a burst with the level released 4.44 W; engine powered at the boot level 4.49 W; engine powered with level 5 held 5.12 W." src="img/apple-ane-idle-power.svg" width="760">
</picture>

Holding level 5 costs about 0.6 W over a powered engine at the boot level;
after release and autosuspend the machine is back within 0.05 W of its
never-raised idle.

**Raise and release cost:**

| Build | Raise | Release | Cycles |
|---|---|---|---|
| Policy on the 7.3.4 test kernel (runs above) | about 6 ms, worst 9.4 ms | about 6 ms, worst 10.0 ms | all runs above |
| Packaged 0.5.14.5 on 7.3.7 `plus2` (first raise) | 6.0 ms | 5.7 ms | 1 |
| Packaged 0.5.14.5 on 7.3.7 `plus2`, 40 bursts 120 ms apart | max 6.2 ms | max 6.2 ms | 47 |

The 50 ms delayed release was checked with one process holding the device
open: the level was released twice while it stayed open and raised again
for the next burst.

**Stress and soak:** 2,633 raise/release cycles with the recognizer (hold
20 ms), and 1,096 cycles over 2,230 detector calls in 10 minutes (hold
250 ms); every output exact, no wedge, no DART fault, no policy error. The
packaged 0.5.14.5 driver on 7.3.7 `plus2`, with the six-domain J314c tree
and the policy off (`perf_level=0`), ran a 10-minute soak of a small
resident affine layer: **6,235,011 checked inferences (12,470,684 jobs), 0
DART faults.**

Data: [policy-blocks.csv](data/apple-ane/policy-blocks.csv) (one row per
16 s or longer block; `mode` is `boot`, `fixed5` or `policy_hold<ms>`;
the back-to-back policy rows held for 250 ms, which makes no difference
when jobs follow each other) and [idle-power.csv](data/apple-ane/idle-power.csv).

## What was tested on which machine

| Machine | Kernel | Driver | Tested | Result |
|---|---|---|---|---|
| MacBook Pro 14-inch (M1 Max, T6001, J314c) | 7.3.4 test kernels | 0.5.14.3, and test builds with the fixes above | earlier qualification (377,858 jobs, see [apple-ane.md](apple-ane.md)); every run on this page | pass |
| same | 7.3.7 `plus1`, release device tree applied by a test overlay | 0.5.14.4 packaged; test build with the `-EIO` fix | device-absent control; admission of all three DART banks; 6 multiply/add jobs exact; recognizer and detector outputs identical to the 7.3.4 runs; 10-minute recognizer soak, 41,710 calls | pass, 0 DART faults |
| same | 7.3.7 `plus2` (with 0074), release device tree applied by a test overlay | 0.5.14.5 packaged | 6 jobs exact at level 0 and level 5, identical between levels; raise, release and hold timer (above); 10-minute soak, 6.2M inferences | pass, 0 DART faults; recognizer and detector not run (the test tooling expects the five-domain tree) |
| same | 7.3.7 `plus2` (with 0074), release device tree applied by a test overlay | 0.5.14.6 and 0.5.14.7 built from the package sources, loaded in turn | device-absent control; three-bank admission; 6 jobs exact on each; recognizer and both detector gates; per-client fdinfo checks and latency A/B ([apple-ane.md](apple-ane.md#per-client-usage-fdinfo-05147)) | pass, 0 DART faults, no kernel warnings |
| same | 7.3.7 `plus2` (with 0074), release device tree applied by a test overlay | 0.5.14.9 built from the package sources | both completion waits: outputs, CPU time, latency and energy A/B, soak, close, kill and timeout during jobs ([apple-ane.md](apple-ane.md#completion-wait-05149)) | pass, 0 DART faults; slower detector at level 5 with `tm_wait=1` |
| same | 7.3.7 `plus1` and `plus2` as packaged, boot-loader tree without ANE nodes | 0.5.14.4, 0.5.14.5 | `modprobe apple-ane enable=1` | refuses with `ENODEV`, as designed |
| Mac mini (M1, T8103, J274) | 7.3.4 test kernel that adds the M1 ANE nodes at boot | test build with an M1 table (**not** in the package) | 6 jobs exact; 10-minute soak, 8,904 jobs; a 195-task recognizer build agreed with a CPU reference (cosine 0.99986) and repeated byte-identically for 869 calls (5 min) and 8,763 calls (30 min) | pass, 0 DART faults, after giving the middle bank's SID 15 the SID 0 root, as on the M1 Max. The package does not enable this SoC |
| Mac mini (M2, T8112) | – | not this driver | its engine (H14) runs firmware and needs a different driver | not supported |
| M1 Pro (T6000), M1 Ultra (T6002), M2 Pro/Max and later | – | – | – | not tested |

System sleep with the driver loaded (and with a level held), and concurrent
clients, are still untested on every machine.

## Reproducing the charts

The images in `img/apple-ane-*.svg` were produced with matplotlib 3.10.9 in
the `python:3.12-slim` container below; with that image and version the
output is identical byte for byte. From the repository root:

```sh
podman run --rm --userns=keep-id -e MPLCONFIGDIR=/tmp/mpl \
  -v "$PWD:/src:z" -w /src \
  docker.io/library/python@sha256:5e2bdb1b0d542d5039cffb8181c65930093949194a65c365dfb1b0fe13a4fa5b \
  sh -c 'pip install -q --target /tmp/deps matplotlib==3.10.9 &&
         PYTHONPATH=/tmp/deps python3 scripts/apple-ane-charts.py'
```

Each chart comes in a light and a dark (`-dark`) version; the pages pick
one with `<picture>`. To change a chart, change the CSV and rerun the
script.
