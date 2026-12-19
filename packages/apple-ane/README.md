# apple-ane: M1 Pro and Max H13 accelerator (DKMS sources)

This is an explicit-load driver for a trusted, privileged client on a
16 KiB-page kernel. J314c uses its base DT; J314s uses an opt-in early overlay.
Installing this package does not change a boot image, register a DKMS
module, load a driver, or enable a service. No firmware or models are included.

Build the source and binary RPM using `scripts/make-srpm.sh apple-ane OUT`
and `rpmbuild --rebuild` on the resulting SRPM. Install the `apple-ane`
RPM and the matching kernel-devel package. For the selected running kernel:

```sh
sudo dkms add apple-ane/0.5.14.9
sudo dkms install apple-ane/0.5.14.9 -k "$(uname -r)"
sudo modprobe apple-ane enable=1
```

On J314s add `apple_ane.j314s=active` **only to the selected boot entry**.
Kernel patch 0075 checks the board, SoC, power-manager range and existing
resources before adding the engine and its suppliers to a private copy of
the firmware tree. This preserves the ESP and leaves the PMP report and
performance levels alone. For automatic explicit load on that entry also add
`systemd.wants=apple-ane-j314s.service`. Keep a known-working entry without
these arguments. The driver validates the owned streams again at acquisition.
For a read-only post-submit health check, `device/scratch_intact` below
`/sys/class/accel/accel0` returns `1` while the private 16 KiB SID-15 page
remains zero, or `0` if changed or unavailable. No page contents are exposed.

On J314c the kernel must contain patches 0070–0073, `CONFIG_APPLE_DART_ANE=m`,
and have received the matching DT **from the bootloader**. The module
rejects an absent or incompatible tree. Do not substitute generic DART
compatibles. Once enabled, the provider stays resident until the next
boot. Its scoped sleep callbacks passed a platform PM test; unattended
system sleep has not been qualified. Use a separate test boot.
Remove the DKMS installation with `dkms remove apple-ane/0.5.14.9 --all`
before removing the RPM. Run that on a boot where ANE is not in use.

Optional (0.5.14.5): `perf_level=5` raises the engine's performance level
while jobs arrive and releases it `perf_hold_ms` (default 50) after the
last one. It needs a tree with kernel patch 0074 and a running PMP;
otherwise `perf_state` reads `unavailable` and nothing changes. It is off
by default because it costs more energy above idle per call; see the
notes below for the measurements.

M1 Pro and sustained work (0.5.14.8): the level works on J314s too. Its
firmware tree lacks the window and the PMP report the level needs;
`perf_fixup=1` makes the driver supply them (it enables the PMP report
entry `report@a`, which stays enabled, powered off, until restart).
`perf_sustain_ms` (default 0: raise at the first job) raises the level
only once the engine has been busy that long within `perf_window_ms`
(default 1000), so short, sporadic work stays at the boot level. All
knobs are module parameters (for example in `/etc/modprobe.d`) and
sysfs files; see [the driver notes](../../docs/apple-ane.md#m1-pro-and-the-sustained-busy-policy-05148).

Completion wait (0.5.14.9): `tm_wait` selects how a submit waits for its
job: `0` (default) polls every microsecond as before, `1` sleeps through
most of the program's usual time and then polls in steps of at most
`tm_poll_max_us` (default 50). It can be changed at run time in
`/sys/module/ane/parameters/tm_wait`; `tm_wait_state` in the device's sysfs
directory counts looks and sleeps and how late completions were noticed. See [the driver notes](../../docs/apple-ane.md#completion-wait-05149).

Per-client usage (0.5.14.7): `/proc/<pid>/fdinfo/<fd>` of an open
`/dev/accel/accel0` carries the standard DRM client keys:
`drm-driver: ane`, `drm-client-id`, `drm-engine-ane` (busy time in ns,
the same submit-to-completion windows as the device's `ane_stats`
`busy_ns`), `ane-jobs` and the client's buffer memory
(`drm-total-memory`, `drm-shared-memory`, `drm-resident-memory`). With
`stats=0` the engine keys are left out. Generic tools that scan only DRM
nodes (major 226), such as `nvtop` and `gputop`, do not list accel
devices; see the [driver notes](../../docs/apple-ane.md#per-client-usage-fdinfo-05147).

## Measurements

Measured on a MacBook Pro 14-inch (M1 Max). More charts, the data and the
script that draws them: [measurements and charts](../../docs/apple-ane-performance.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../../docs/img/apple-ane-eio-runs-dark.svg">
  <img alt="Calls per run, log scale: before the 0.5.14.4 fix a run failed with -EIO at call 1,269 with no other load and at call 1 with CPU contention; after it, soaks of 42,423, 42,430, 26,991 and 3,509 calls had zero failures." src="../../docs/img/apple-ane-eio-runs.svg" width="760">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="../../docs/img/apple-ane-level-steady-dark.svg">
  <img alt="Back-to-back calls with perf_level: recognizer p50 15.6 ms at the boot level, 11.2 at fixed level 5, 10.9 with the policy; detector 24.6, 14.2, 13.8 ms. Gross energy per call falls (136 to 128 mJ, 200 to 163 mJ) while energy above idle rises (61 to 75 mJ, 78 to 96 mJ)." src="../../docs/img/apple-ane-level-steady.svg" width="760">
</picture>

See [the driver and qualification notes](../../docs/apple-ane.md) in the
source repository. Source: Eileen Yoon's ANE driver via
[omarchy-ane v0.5.14](https://github.com/joshuaswarren/omarchy-ane/tree/7a8963096b49409a6a38c7df3358bccd457ab368/ane);
the MIT notice and individual SPDX licences are retained.
