# MSR scaler and colour-space converter (apple-msr, dkms-apple-msr)

| | |
|---|---|
| package | `apple-msr`, `dkms-apple-msr` ([packages/apple-msr](../packages/apple-msr/README.md)) |
| sources | `packages/apple-msr/src/`: the Asahi tree's `drivers/media/platform/apple/msr` at 201be96df565 (the base of this project's 7.3.4 kernel) plus `patches/`; `src/overlay/`: this project |
| decision | [decisions/261202-123137-01-msr-as-dkms-package.md](decisions/261202-123137-01-msr-as-dkms-package.md) |

## What it is

The MSR is a fixed-function memory-to-memory scaler and colour-space
converter: a polyphase scaler (15 horizontal and 9 vertical taps, 32
phases), chroma up/downsampling, YCbCr matrices before and after scaling,
de-gamma and gamma tables and a 3x3 primaries matrix. It is register
programmed, with no firmware, behind its own DART. M1 Pro/Max/Ultra have
it twice per die (`msr0`, `msr1`; M1 Pro only `msr0`); M2 and later have
one.

The Asahi 7.3 tree added a V4L2 mem2mem driver for it (`apple-msr`,
compatibles `apple,t8112/t8122/t6000/t6020/t6030/t6031-msr`; t8103 is
disabled pending tests) and the device-tree nodes for t600x, t602x, t603x,
t8112 and t8122. This project's kernel builds it (`CONFIG_VIDEO_APPLE_MSR=m`).

## Why a package

1. **Machines on older device trees have no MSR node.** The device tree
   comes from the boot image (m1n1 stage 2), not from the kernel package;
   a machine whose boot image carries a tree from before 7.3 has no
   `msr@40b000000`, so the driver never binds. `msr-overlay` adds the node
   and its DART to the running tree with a device-tree changeset (the same
   nodes as the Asahi 7.3 `t600x-dieX.dtsi`, die 0), resolving the AIC and
   the `msr0`/`msr0_ase_core` power domains on the live tree by compatible
   and label and giving them a phandle if nothing referenced them before.
   No boot-image change; it refuses to run where the node exists.
2. **Two driver bugs** (patches):
   - 0001: `buf_prepare()` recomputed the stride the hardware walks with a
     2-byte alignment while the format ioctls lay buffers out with a
     16-byte one: every width whose lines are not a multiple of 16 bytes was
     sheared. It now takes `bytesperline`. Imported OUTPUT buffers may
     start at a `data_offset`.
   - 0002: no recovery from a lost completion interrupt (the device and
     every later STREAMOFF/close would wait forever), and the shared
     interrupt handler dereferenced a NULL context when no job ran. A
     2-second watchdog now fails the job and resets the block.

## Status: does not work yet

**The driver as shipped never completes a job on an M1 Pro, and the obvious
fix reset the machine. This package is not usable yet; do not install it
on a machine that does other work.** What was run (2026-12-02, one M1 Pro,
t6000, this project's 7.3.4 kernel and the 7.3.4 device tree in the boot
image, PMP running):

1. **The node and the stock driver.** With a 7.3.4 tree the node is in the
   boot device tree and the in-tree `apple-msr` binds at boot
   (`HW Version: b001f`, `/dev/video1`); `msr-overlay` is not needed
   there. Its DART initialises (16 streams, 32 -> 42-bit).
2. **The first job never completed.** `msrtest` (1920x1080 NV12 to
   1280x720 NV12, MMAP buffers) queued one job: no interrupt arrived (the
   line's count stayed 0, nothing logged), and closing the device then
   blocked the process in `v4l2_m2m_cancel_job` (uninterruptible) until
   the machine was restarted: the hang patch 0002's watchdog is for.
3. **Cause: no power domain is attached.** The node has two power domains
   (here the PMP report entry `pmp-msr0` and `msr0_ase_core`). The driver
   core attaches a device's domain only when there is exactly one, and the
   driver does not attach them itself, so runtime PM powers nothing. genpd
   showed `pmp-msr0` and `msr0_ase_core` off with the device "active";
   `msr0` was on only because the DART uses it.
4. **Attaching both domains reset the SoC.** A third patch,
   `devm_pm_domain_attach_list()` in probe (the way the ISP driver attaches
   its domains), was loaded in place of the stock module: the machine reset
   within about a second of `insmod` (PMU "1 boot error, 0 panics"; no
   kernel log survived) and came back on the same kernel. That patch is not
   in this package.

Candidate causes, not yet separated: powering the ASE core (or the
`pmp-msr0` report entry) in the order genpd chose; the PMP's handling of a
report entry turned on while it runs; or a register access during probe
while one domain was still off. Next steps belong on a lab machine with a
dead-man timer, one variable per boot: attach only `msr0_ase_core` on a
tree without the PMP (`msr-overlay` without `pmp=1` on an older tree gives
exactly that); then only the PMP entry; and trace macOS's MSR power-up
under the m1n1 hypervisor if both fail.

### Test method, for when it runs

- Correctness: `msrtest` (a small V4L2 client) converts the same frames as
  FFmpeg's swscale with exact rounding and full chroma interpolation
  (`lanczos+accurate_rnd+full_chroma_int`), and PSNR is computed against
  it. For calibration, two good software scalers (swscale bicubic against
  lanczos) differ by 54-57 dB on these frames, bilinear against lanczos
  by 41-48 dB.
- Throughput and power: frames per second over thousands of frames, and
  SMC "Total System Power" sampled at 5 Hz during the run, against the
  same jobs on the CPU (FFmpeg swscale, one thread and all threads).
- The dma-buf chain: MSR CAPTURE buffers exported and queued on the AVE
  encoder's OUTPUT queue (`msr2ave`), and GStreamer's
  `v4l2slh264dec ! v4l2convert ! v4l2h264enc` (AVD, MSR, AVE; all three
  elements are in Fedora's GStreamer 1.28).

## Limitations and open items

- One instance: the driver probes only the first MSR (no multi-core
  scheduling); `msr1` is idle.
- Crop is accepted by the selection API but not programmed.
- The ASE (edge enhancement) block is configured off; histogram and dither
  are off.
- FFmpeg has no V4L2 mem2mem scaling filter upstream; GStreamer's
  `v4l2convert` is the ready-made user.
- t6002: `msr-overlay` supports die 0 behind `t6002=1`, untested.

## Upstream status

The driver is in the Asahi tree (not mainline). The two fixes are this
project's and have not been submitted.
