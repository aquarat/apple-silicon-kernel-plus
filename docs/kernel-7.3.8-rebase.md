# Kernel 7.3.8 (plus1 to plus3): the rebase

This records the move of `packages/kernel` from Asahi 7.3.7 (`plus5`) to
Asahi 7.3.8: what is pinned, what Asahi changed, why the release
sorts where it does, what changed in the patches, how it was checked, and
what is still untested.

`plus1` was the rebase alone and was only built for tests. `plus2` adds five
fixes from 7.3.9 ([backports-7.3.9.md](backports-7.3.9.md)). `plus3` adds 0082, a
device-tree fix for the t600x MSR scaler ([below](#plus3)).

**Status: `plus2` was booted and checked on one machine**, a 14-inch M1 Max MacBook Pro
([Hardware test](#hardware-test)). Thunderbolt has not been tested on it.

## Pins (`packages/kernel/kernel-plus.conf`)

| | value |
|---|---|
| Asahi tree | `asahi-wip` at `8e06d4a23baec51dc8744fe91d4f13398814a299`, which is also the tag `asahi-7.3.8-1` (its Makefile: 7.3.8); kept in this project's fork as tag `plus/asahi-wip-7.3.8-8e06d4a23bae` |
| kernel.org tarball | `linux-7.3.8.tar.xz`, sha256 `92e118f37ec9971bb20f91144cc5907fac4af7899f60109681ce2462e0e22eec` (kernel.org `sha256sums.asc`) |
| Fedora SRPM | `kernel-7.3.8-200.fc44.src.rpm` from Koji, sha256 `db34285cfe686fa0ce43686e2b64fc13521861cfa6c7224d64aaab8dc4309baf` |
| release | `PKGRELEASE=900.asahiwip`, `BUILDID=plus2`; now `plus3` |

When it was pinned (18 December 2026), kernel.org's newest stable release
was 7.3.9, for which Asahi had no tag, and `@asahi` shipped
`7.3.4-401.asahi`.

Fedora's `patch-7.3-redhat.patch` of 7.3.8-200 applies to the Asahi tree
without conflicts or fuzz (three hunks with line offsets); the generated
patch has sha256
`ff48934b1a6b423d9e6189701e79b52f6a417cff545fb7b5a1b28408b448c78d`.

## What Asahi changed

Compared by content, not by title: the patch ids of every non-merge commit
above the stable tag, and the whole difference from the stable tag, file by
file (which also covers the merges).

- All 1053 commits of the old pin are in the new one with the same patch
  id. There are two new ones, both fixups.
- **`fixup! thunderbolt: Add Apple Silicon support`**: one line in
  `drivers/thunderbolt/apple.c`. The cable speed the USB Type-C code
  reports for a USB4 connection selected 20 Gb/s per lane only when it was
  exactly "USB4 Gen 3"; it is now "Gen 3 or faster", so USB4 v2 and
  Thunderbolt 5 cables are no longer set up as slower ones. It is in
  `apple_cio_tbt_switch_set()`, which none of 0020-0027 touches: 0020 sets
  a flag in `apple_nhi_probe()` and 0025 changes the router's UID there.
- **`fixup! rust: helpers: Add dma_mapping_error() helper`**: moves an
  `#include` out of `#ifdef CONFIG_DMA_SHARED_BUFFER`. This project's
  configuration sets that option, so nothing changes here.

Everything else that is new comes from kernel.org's 7.3.8.

## Release ordering

A new Linux version starts again at `900.asahiwip` and `plus1`
([kernel-release-naming.md](kernel-release-naming.md)). `7.3.8` decides
before the release, so `plus1` sorts above 7.3.7's `plus5`, above `@asahi`'s
`7.3.4-401.asahi`, and, by its 900, above a future `7.3.8-40x.asahi` and
Fedora's `7.3.8-200`.

## Patches

53 of the 59 patches are those of 7.3.7 `plus5`. All of them apply without
fuzz. The others are 0081 (device trees for `APPLE_USE_PMP` builds,
[pmp-t6002-t8112.md](pmp-t6002-t8112.md), merged separately) and 0090-0094.

- 51 apply at the same lines and their files are unchanged.
- **0042** (cpufreq boost limits) and **0052** (export of
  `perf_event_read_local()`) apply 8 and 6 lines further down, because
  stable added code above them in the same files; their files are
  regenerated with the new line numbers. Both additions are elsewhere:
  `cpufreq_driver_target()` now refuses an inactive policy, and the perf
  changes are to the `sigtrap` and software-event paths.
- 0050 and 0051 patch `kernel/sched/core.c`, where stable changed how core
  scheduling ranks deadline-server picks. The functions they touch did not
  change.
- None of them is upstream in 7.3.8. The btrfs fs-verity fix that was 0040
  (dropped in 7.3.7 `plus1`, where Fedora carried it) is now in kernel.org's
  7.3.8 too.

## Configs

No change: `PREP_CHECK=1 scripts/make-srpm.sh kernel` passes with the
overlays of 7.3.7 `plus5`.

## DKMS packages

- **apple-avd.** `scripts/rebase-avd.sh` against the 7.3.8 SRPM: all
  patches apply and the result is identical to `packages/apple-avd/src`.
  `BUILD_EXCLUSIVE_KERNEL` (`^7\.[23]\.`) covers 7.3.8.
- **apple-ave**, **apple-msr.** No change; the bound of apple-msr
  (`^7\.3\.`) covers 7.3.8, apple-ave has none. Asahi's in-tree MSR driver
  did not change between the two pins.
- **apple-ane.** Its bound lists kernels one by one; 7.3.8 is added
  (`^7\.3\.[478]-.*asahi.*\+16k$`) as `0.5.14.8-3`. The source is
  unchanged.

## Build checks

On an M1 Max (aarch64, Fedora 44), from the SRPM this branch makes (`plus2`;
`plus1` gave the same results):

- `PREP_CHECK=1 scripts/make-srpm.sh kernel out`: release
  `7.3.8-900.asahiwip.plus2.fc44`, patches apply, configs pass.
- The full `rpmbuild --rebuild` with the 16k config: the same 5734 packaged
  modules as 7.3.7 `plus5`, and the same single compiler warning as 7.3.7
  `plus2` (`asm/io.h`, in code this project does not touch).
- Against its `kernel-16k-devel`, as DKMS builds them: `apple-avd.ko`,
  `apple-ave.ko` and `ave-overlay.ko`, `apple-msr.ko` and `msr-overlay.ko`,
  and `ane.ko`. No warnings, no unresolved symbols.
- Compared with the published 7.3.7 `plus5` packages: **every Apple device
  tree is byte-identical**; the only other tree that differs is an Arm
  development board's. In the 16k config only the build salt, the Rust
  compiler version and one new-hardware symbol (`PHY_GOOGLE_USB`) differ.
- `scripts/kernel-build-check.sh` passes (the `kernel-build` workflow).
- That build was made before 0081 was merged. The SRPM with 0081 differs from
  it in that patch and its changelog line only; all 120 Apple device trees
  built with it are byte-identical to the built packages', and no package
  ships the two source files it changes.
- `apple-pmp-enable` 1.2 on the 7.3.8 trees: `pmp-dtb check` passes against
  flag builds for `t6000-j314s`, `t6001-j314c`, `t6001-j375c` and
  `t6002-j375d`; the stock and flag trees equal the 7.3.7 ones in its tests,
  and the patched digests of the three candidate boards are the pinned ones.

## plus3

0082 corrects the DART type of the MSR scalers in the t600x device trees
([apple-msr.md](apple-msr.md#t600x-m1-promax)). No code and no config change.

- `PREP_CHECK=1 scripts/make-srpm.sh kernel out`: release
  `7.3.8-900.asahiwip.plus3.fc44`, patches apply, configs pass.
- All 120 Apple device trees built from the `plus2` source (control: equal
  to the trees above) and again with 0082: six differ (`t6000-j314s`,
  `t6000-j316s`, `t6001-j314c`, `t6001-j316c`, `t6001-j375c`,
  `t6002-j375d`), only in the `compatible` of `iommu@40b200000` and
  `iommu@505200000`, the scalers' DARTs.
- `pmp-dtb check` still passes against flag builds for the four boards
  above. The trees' hashes are new, so the 7.3.7 candidate rows of
  `apple-pmp-enable` match `plus2` but not `plus3`.
- The packages of `plus3` were not built in full or booted. The fix itself
  was tested with the corrected node added to a running 7.3.4 kernel.

## Hardware test

18 December 2026, `plus2` built from this branch before 0081 was merged, on a
14-inch MacBook Pro (M1 Max), as a one-shot boot that returns to the old
kernel by itself:

- boot, Wi-Fi, NVMe (1 GiB written and read back), Honeykrisp, per-process
  GPU use in fdinfo, the boot watchdog (0005);
- a macOS 13.6 guest under KVM: ready in 17 s, hashes on four CPUs and 512 MiB
  of disk data correct, no panic;
- the PMP and `apple-cpu-memvote` with 0059's rules;
- `apple-avd`: 300 H.264 frames bit-exact against software; `apple-ave`: H.264
  1080p, 60 of 60 frames, 44.3 dB, 6.2 ms per frame with the PMP vote;
  `apple-ane`: loads and refuses without a Neural Engine node, as designed;
- a 20-minute mixed soak without an error: 31,900 memory cgroups created and
  removed in nested pairs, 766,000 `execve()` calls under signals, 21,000
  reflink copies of files being written with compression and compared, 214
  bit-exact decodes, 24 guests one after the other, GPU load and Wi-Fi;
- no kernel warning that the same machine had not logged with 7.3.7, where
  the late DART probe (`iommu.c:656`) appears on some boots too.

Two things looked wrong and are not new: stock ffmpeg's `h264_v4l2m2m` crashes
on 1080-line input (with 1088 lines it works), and `apple-ave`'s HEVC output
does not decode and logs DART stream 1 faults on this laptop. A boot of
7.3.7 `plus4` with the same driver source, firmware files and commands
behaved the same, and the H.264 and HEVC output was byte-identical on both
kernels.

## Not done

- Not tested on 7.3.8: Thunderbolt networking and its link speeds, tunnelled
  PCIe and NVMe enclosures, the 10GbE port, Neural Engine jobs, system sleep,
  and every machine other than the M1 Max laptop. The Thunderbolt fixup
  needs a USB4 v2 or Thunderbolt 5 cable to make a difference. The five
  bugs fixed by 0090-0094 were not reproduced.
- `apple-pmp-enable` validates device trees by hash and by kernel release,
  so it refuses 7.3.8 until a row is added. The `plus2` trees of the listed
  boards have the same hashes as in its 7.3.7 candidate rows; the `plus3`
  trees do not
  ([pmp-enable.md](pmp-enable.md#adding-a-kernel-or-a-board-maintainers)).
