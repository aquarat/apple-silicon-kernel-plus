# apple-msr: the MSR scaler and colour-space converter (DKMS)

The MSR is the fixed-function memory-to-memory scaler and colour-space
converter of Apple silicon SoCs (macOS uses it for video scaling and
format conversion). The Asahi Linux kernel tree has a V4L2 mem2mem driver
for it since 7.3 (`drivers/media/platform/apple/msr`, `apple-msr`). This
package carries that driver with two fixes, and `msr-overlay`, which adds
the MSR node to a running device tree that has none.

Measurements, tests and limitations: [docs/apple-msr.md](../../docs/apple-msr.md).

**Not usable yet.** With these fixes (and the corrected interrupt numbers)
the MSR starts jobs on an M1 Max, but every job ends with the block's own
timeout and no output; finding what the driver leaves out needs reverse
engineering. Loading the power-domain fix on an M1 Pro that had booted with
the stock driver bound once reset the machine (not reproduced on the M1
Max). Details and next steps in the document. Do not install this on a
machine that does other work, and do not open the in-tree `apple-msr`
device on a 7.3 kernel with a 7.3 device tree: the first job hangs the
opening process until a restart.

## What it does

- One V4L2 mem2mem video device (`apple-msr`, multi-planar API). The
  driver offers NV12, NV16, NV24, P010, P210, P012, 8-bit RGBA/RGBX/BGRA and
  10-bit RGB(A) 1010102 in and out; up- and downscaling; BT.601/709/2020
  YCbCr matrices, limited/full range, transfer-function and primaries
  conversion; 90-degree rotation and flips; MMAP and DMABUF buffers on both
  queues. Which of these have been checked on hardware, and how well they
  match a software reference, is in docs/apple-msr.md.
- The crop selection is accepted but not applied by the hardware yet.
- GStreamer's `v4l2convert` element uses it (scaling and conversion in a
  pipeline, with dma-buf to and from decoders and encoders). FFmpeg has no
  V4L2 mem2mem scaling filter upstream.
- Only the first MSR instance is used (the driver has no multi-core
  scheduling yet; t6001/t6002 have two per die).

## Fixes (patches/)

- 0001: the hardware is programmed with the stride user space was given.
  The driver recomputed it with a different alignment, so any width whose
  line is not a multiple of 16 bytes (854x480 NV12, for one) came out
  sheared. Imported OUTPUT buffers may start at a `data_offset`.
- 0002: a job whose completion interrupt never arrives is failed by a
  2-second watchdog (the block is reset) instead of blocking the device and
  every later STREAMOFF/close; an interrupt with no job running is ignored
  instead of dereferencing a NULL context.
- 0003: both power domains of the node (the block or its PMP report entry,
  and the ASE core) are attached and follow runtime PM; the driver core
  attaches none when a device has more than one, so nothing was powered.

The t600x device trees' MSR interrupt numbers are wrong as well (off by
100); that fix is a kernel patch (`packages/kernel/patches/0080-*`).

## msr-overlay

Machines whose boot image carries a device tree from before Asahi's 7.3
trees have no `msr@40b000000` node, so the driver never binds. `msr-overlay`
adds the node and its DART (the Asahi 7.3 `t600x-dieX.dtsi` nodes for die
0, with the interrupt numbers corrected to 1085/1087 and 1086) with live
device-tree changesets, resolving the interrupt controller and the
`msr0`/`msr0_ase_core` power domains on the running tree by compatible and
label. The DART goes in first and gets its phandle before the MSR node
refers to it (a node attached by a changeset otherwise ends up with phandle
0). It does nothing on a tree that has the node.

- t6000 (M1 Pro) and t6001 (M1 Max): supported; t6001 tested.
- t6002 (M1 Ultra): die 0's MSR, only with `t6002=1` (not run on hardware).
- `pmp=1` uses the PMP report entry `pmp-msr0` as the first power domain,
  for machines running the PMP; `pmp_enable_report=1` also sets that entry's
  status to okay when the boot tree has it disabled.
- The overlay cannot be removed from a running kernel (unbinding the DART
  from a powered-down block can hang the fabric); load it once per boot.

`apple-msr-overlay.service` runs `msr-overlay-load` at boot, which loads the
module only on a t6000/t6001 whose tree lacks the node. The package does not
enable it:

    sudo systemctl enable --now apple-msr-overlay.service

## Build and install

DKMS builds both modules for each installed 7.3.x kernel with its -devel
package; they go to `extra/`, and `/usr/lib/depmod.d/apple-msr.conf` makes
modprobe prefer this `apple-msr` to the in-tree one. By hand:

    make -C src KDIR=/lib/modules/$(uname -r)/build
    sudo insmod src/apple-msr.ko
    sudo insmod src/overlay/msr-overlay.ko   # only if the tree has no MSR node

## Provenance and licence

`src/msr*.c`, `src/msr*.h`: the Asahi Linux kernel tree at 201be96df565
(the base of this project's 7.3.4 kernel), GPL-2.0-only, with
`patches/` applied. `src/overlay/` and the packaging: this project,
GPL-2.0-only.
