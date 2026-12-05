# Kernel 7.3.7 (plus1): the rebase

This records the move of `packages/kernel` from Asahi 7.3.4 (`plus9`) to
Asahi 7.3.7 (`plus1`): what is pinned, why the release sorts where it
does, what changed in the patches and configs, how it was checked, and
what is still untested.

**Status: compile-tested only.** Nothing in this release has been booted.
It needs a boot test on hardware (Thunderbolt, the 10GbE port, a KVM
guest, the DKMS modules; release-process.md) before it is merged.

## Pins (`packages/kernel/kernel-plus.conf`)

| | value |
|---|---|
| Asahi tree | `asahi-wip` at `5d06d9e81445f566b7552eb4ec9ba38e83975624` (its Makefile: 7.3.7); kept in this project's fork as tag `plus/asahi-wip-7.3.7-5d06d9e81445` |
| kernel.org tarball | `linux-7.3.7.tar.xz`, sha256 `c4cbb90c12f90d59e49320b9ab0b5e7b7de0c15dd56ede5bc0c81ba16b30e59d` (kernel.org `sha256sums.asc`) |
| Fedora SRPM | `kernel-7.3.7-200.fc44.src.rpm` from Koji, sha256 `57d3987e7b8b965d6cccd8c8073dd1c432bc0185781f381e5a4e1b8375940df5` |
| release | `PKGRELEASE=900.asahiwip`, `BUILDID=plus1` |

The commit is Asahi's release tag `asahi-7.3.7-1` plus one MSR driver
fixup. When it was pinned (December 2026), kernel.org's newest stable
release was 7.3.7, and `@asahi` shipped `7.3.4-401.asahi`.

Fedora's `patch-7.3-redhat.patch` of 7.3.7-200 applies to the Asahi tree
without conflicts; the generated patch has sha256
`9221a9971c003ae8bb3d119de27bcab1fb37f769a2e0bacfc82ec34a7e8f6d07`.

## Release ordering

The maintainer guide's rule for a new Linux version applies:
`PKGRELEASE=900.asahiwip`, `BUILDID=plus1` (7.3.4 had kept counting from
7.3.1, `plus5` after `plus4`; this release does not). The version decides
before the release, so `plus1` on 7.3.7 sorts above 7.3.4's `plus9`.
Checked with `rpmdev-vercmp`:

```
7.3.7-900.asahiwip.plus1.fc44 > 7.3.4-900.asahiwip.plus9.fc44 (this project's previous)
7.3.7-900.asahiwip.plus1.fc44 > 7.3.4-401.asahi.fc44          (@asahi's current)
7.3.7-900.asahiwip.plus1.fc44 > 7.3.7-400.asahi.fc44          (a future @asahi 7.3.7)
7.3.7-900.asahiwip.plus1.fc44 > 7.3.7-200.fc44                (Fedora's)
```

## Patches

All patches were rebased with `git am --3way` onto the tarball plus the
new `patch-7.3-redhat.patch` (the Asahi tree and Fedora's patch), then
written back under their old file names with `git format-patch -N
--zero-commit --no-signature`.

- **44 patches apply unchanged.** Their diffs are identical; only header
  lines differ: blob ids in the `index` lines, the hunk line numbers where
  context moved (0010, 0011, 0014, 0022, 0042, 0051, 0052, 0070 and 0080),
  zeroed `From` commit ids (0070-0073 had real ones), one-line `Subject`
  headers without a series number (0035-0037, 0045-0049), and no
  `git format-patch` version trailer.
- **0040 (btrfs fs-verity, mainline `254e15591ee4`) is dropped.** Fedora
  carries the same one-line change in its own `patch-7.3-redhat.patch` from
  `kernel-7.3.6-0` on (its changelog: "btrfs: fix the fsverity callback
  where unexpected range is verified (Qu Wenruo)"), so the base already has
  it and the patch no longer applies. kernel.org 7.3.7 does not have it.
  [btrfs-fsverity-partial-folio.md](btrfs-fsverity-partial-folio.md).
- **0070-0073 (Neural Engine, default off)** apply unchanged; 0070's
  hunks move by one line (the T6001/T6002 device trees gained lines above
  them). Nothing else in them changed.
- **0080 (t600x MSR interrupts)** is still needed: the 7.3.7 tree's
  `t600x-dieX.dtsi` still has 1185/1187/1186 and 1191/1193/1192. Its
  context moved because the MSR nodes gained `power-domain-names`.
- 0001's credit paragraph and the `Signed-off-by:` lines are kept;
  `kvm.emulate_nisv_ldst` (0002) still defaults to on.

## Configs

`CONFIG_HID_APPLE_ACTUATOR` is new in this Asahi tree: userspace-controlled
trackpad haptics of M2 and later MacBooks (`hid-apple-actuator`). It
depends only on `HID`, so Fedora's `%prep` check stopped on it as unset for
every architecture:

- `plus-aarch64.config`: `m`, like the other drivers of Apple hardware;
- `plus-other.config` (new; the `other` group is x86_64, ppc64le and
  riscv64, none of which this project builds): not set.

With that, `PREP_CHECK=1 scripts/make-srpm.sh kernel` passes: the patches
apply and Fedora's config checks pass.

## DKMS packages

- **apple-avd.** `scripts/rebase-avd.sh` against the 7.3.7 SRPM: all
  patches in `packages/apple-avd/patches` apply, and the result is
  identical to `packages/apple-avd/src`. The package does not change;
  `BUILD_EXCLUSIVE_KERNEL` (`^7\.[23]\.`) covers 7.3.7.
- **apple-ave.** No kernel bound; the driver and overlay build against the
  7.3.7 tree.
- **apple-msr.** `BUILD_EXCLUSIVE_KERNEL` (`^7\.3\.`) covers 7.3.7, and the
  module builds against it. Its source is still the 7.3.4 tree's driver
  (201be96df565) with this project's patches. The 7.3.7 tree's in-tree
  driver has moved on (interchange formats, DMA-SG buffers, crop,
  chroma siting, background fill, the PIO DMA block); none of those commits
  touches what the package's patches fix. Rebasing the package onto them
  is separate work.
- **apple-ane.** Its `BUILD_EXCLUSIVE_KERNEL` named 7.3.4 only, so DKMS
  would have refused a 7.3.7 kernel. It is widened to 7.3.4 and 7.3.7
  (`^7\.3\.[47]-.*asahi.*\+16k$`), as `0.5.14.4-2`; the source is
  unchanged. This is the only change the rebase makes to the Neural Engine
  work, in a commit of its own.

## Build checks

On an M1 Max (aarch64, Fedora 44), from the SRPM this branch makes:

- `PREP_CHECK=1 scripts/make-srpm.sh kernel out`: release
  `7.3.7-900.asahiwip.plus1.fc44`, patches apply, configs pass.
- `scripts/kernel-build-check.sh` (what the `kernel-build` workflow runs):
  the 23 C/Rust files the patches touch compile, all 120 Apple device
  trees build, apple-avd and apple-ave compile.
- A full build in the same prepared tree with the 16k config
  (`make Image modules dtbs`): the kernel image, 5947 modules and the
  device trees, with one compiler warning, in `myri10ge` (not touched by
  this project).
- Against that full build (its `Module.symvers`, so unresolved symbols
  fail), as DKMS builds them: `apple-avd.ko`, `apple-ave.ko` and
  `ave-overlay.ko`, `apple-msr.ko` and `msr-overlay.ko`, and `ane.ko`
  (which uses 0072's DART provider). No warnings.

The binary RPMs (`rpmbuild --rebuild`) were not built; COPR builds them
after the merge.

## Not done

- No boot on hardware: Thunderbolt networking and tunnelled PCIe, the
  10GbE port, KVM macOS guests, the PMP requests and GPU report, the DKMS
  modules, and the Neural Engine path (0070-0073 with `apple-ane`) are
  untested on 7.3.7.
- `apple-pmp-enable` validates device trees by hash, so it refuses the
  7.3.7 trees until they are validated
  ([pmp-enable.md](pmp-enable.md#adding-a-kernel-or-a-board-maintainers)).
  Until then the PMP stays off after an update to this kernel.
