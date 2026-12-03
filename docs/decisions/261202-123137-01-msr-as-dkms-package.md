# MSR fixes ship as a DKMS package, not as kernel patches

Date: 2026-12-02 (UTC). Status: decided (agent), for the owner's review.

## Context

The Asahi 7.3 tree this project's kernel is built from already has the MSR
scaler driver (`CONFIG_VIDEO_APPLE_MSR=m`) and the t600x/t602x/t603x/t8112/
t8122 device-tree nodes. Two problems keep it from being usable as shipped:
the driver has a stride bug and no recovery from a lost interrupt, and
machines that boot an older device tree (7.2 and earlier trees in their boot
image) have no MSR node, so the driver never binds.

Patch numbers 0080-0089 of `packages/kernel/patches/` were set aside for this
work.

## Decision

Ship the driver with its fixes, and a small module that adds the node to a
running t6000/t6001 device tree, as `packages/apple-msr` (`dkms-apple-msr`),
built the same way as `apple-avd`: the in-tree driver of the base kernel plus
`patches/`, installed to `extra/` with a depmod override. No kernel patches
for now; 0080-0089 stay free.

## Why

- A DKMS package reaches machines on the current kernel without a kernel
  rebuild or rollout; kernel changes need their own approval and test cycle.
- It follows the `apple-avd` precedent (fixes to an in-tree media driver
  carried as a DKMS package), so the maintainer workflow is the same.
- The device-tree side cannot be a kernel patch anyway: the trees in the
  kernel are already right, and machines whose boot image carries older
  trees are fixed at run time, not by a new boot image.

## Consequences

- If the fixes are wanted in the kernel package too (so no DKMS is needed),
  the two patches apply to `drivers/media/platform/apple/msr/` unchanged
  apart from paths, as 0080 and 0081.
- A new kernel series needs a rebase of `src/`, as for `apple-avd`.
