# apple-ane: M1 Max H13 accelerator (DKMS sources)

This is an explicit-load driver for a trusted, privileged client on a
16 KiB-page T6001 kernel. The board enabled in the base DT is J314c.
Installing this package does not change a boot image, register a DKMS
module, load a driver, or add a service. No firmware or models are included.

Build the source and binary RPM using `scripts/make-srpm.sh apple-ane OUT`
and `rpmbuild --rebuild` on the resulting SRPM. Install the `apple-ane`
RPM and the matching kernel-devel package. For the selected running kernel:

```sh
sudo dkms add apple-ane/0.5.14.5
sudo dkms install apple-ane/0.5.14.5 -k "$(uname -r)"
sudo modprobe apple-ane enable=1
```

The kernel must contain patches 0070–0073, `CONFIG_APPLE_DART_ANE=m`,
and have received the matching DT **from the bootloader**. The module
rejects an absent or incompatible tree. Do not substitute generic DART
compatibles. Once enabled, the provider stays resident until the next
boot. Its scoped sleep callbacks passed a platform PM test; unattended
system sleep has not been qualified. Use a separate test boot.
Remove the DKMS installation with `dkms remove apple-ane/0.5.14.5 --all`
before removing the RPM. Run that on a boot where ANE is not in use.

Optional (0.5.14.5): `perf_level=5` raises the engine's performance level
while jobs arrive and releases it `perf_hold_ms` (default 50) after the
last one. It needs a tree with kernel patch 0074 and a running PMP;
otherwise `perf_state` reads `unavailable` and nothing changes. It is off
by default because it costs more energy above idle per call; see the
notes below for the measurements.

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
