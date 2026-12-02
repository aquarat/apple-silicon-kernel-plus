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
2. **Driver and device-tree bugs** (package patches 0001-0003, kernel
   patch 0080):
   - 0080 (kernel, device tree): the t600x MSR interrupts are off by 100.
     The hardware (and Apple's device trees for t6001 and t6002, both dies)
     uses 1085/1087 for msr0 and 1086 for its DART, 1091/1093/1092 for msr1;
     Asahi's `t600x-dieX.dtsi` says 1185/1187/1186 and 1191/1193/1192. With
     the wrong number no completion interrupt ever arrives. `msr-overlay`
     carries the corrected numbers for machines whose boot tree it fills in;
     machines that boot a 7.3 tree (with the node) need this patch in the
     tree their boot image carries.
   - 0003: the node has two power domains (the block, or its PMP report
     entry, and the ASE core). The driver core attaches a single domain by
     itself but none when there are several, and the driver did not attach
     them, so runtime PM powered nothing. It now attaches the list.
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

**With every fix here, the MSR starts a job, but no job finishes: the
block's own timeout ends each one. This package is not usable yet; do not
install it on a machine that does other work.**

Hardware runs, 2026-12-02:

**M1 Pro (t6000), 7.3.4 kernel and the 7.3.4 device tree from the boot
image, PMP running, a production machine:**

1. With a 7.3.4 tree the node is in the boot device tree and the in-tree
   `apple-msr` binds at boot (`HW Version: b001f`, `/dev/video1`); its DART
   initialises (16 streams, 32 -> 42-bit).
2. The first job (1920x1080 NV12 to 1280x720 NV12) never completed: no
   interrupt (wrong number, 0080), no power to the ASE core (0003), and
   closing the device then blocked the process in `v4l2_m2m_cancel_job`
   until a restart (0002 is the cure for that).
3. Loading a driver with 0003 in place of the bound stock module reset the
   machine within about a second (PMU "1 boot error, 0 panics", no kernel
   log). That was not reproduced on the M1 Max below in the same power
   configuration, so its cause is open; the difference on the M1 Pro was a
   stock driver removed from the same device first, and the 7.3.4 tree's
   own nodes (wrong interrupts) instead of the overlay's.

**M1 Max (t6001), lab machine, one-shot boots of the 7.3.4 kernel (plus7),
boot image with a 7.1 tree (no MSR node, so `msr-overlay` adds it),
dead-man timer armed, one change per boot:**

| boot | configuration | result |
|---|---|---|
| 1 | overlay v1, ASE-core domain only, PMP running | probe fine; the DART node had phandle 0 (a changeset attaches a node before its properties), so the MSR was not behind the IOMMU; no job run |
| 2 | overlay v2 (DART first, then its phandle, then the MSR), interrupts as Asahi's tree (1185) | no interrupt ever; the 2 s watchdog (0002) fails each job; status 0x2 (the block's timeout) |
| 3 | overlay v3, interrupts 1085/1087 (Apple's tree) | interrupts arrive; every job ends with status 0x2 (timeout) after ~780 ms, `RUNNING` 1, frame count 0; same for a plain copy, NV12 to RGBA, and 640x360; no DART fault; domains `msr0` and `msr0_ase_core` on during the job |
| 4 | as 3, PMP driver not loaded (`module_blacklist=pmp`) | identical: not the PMP |
| 5 | PMP running, report entry `pmp-msr0` enabled and both domains attached (0003), the M1 Pro's configuration | no reset; jobs still time out, but after 500 ms instead of ~780 ms (the block runs faster once reported to the PMP) |

So power, interrupts and the IOMMU are now right, and the MSR accepts and
starts jobs; something in the job programming the driver does not do on
t600x keeps the pipeline from producing output. The driver never touches
the `piodma` and `dpe` register ranges its node declares, and it programs
the ASE (edge enhancement) block with fixed values; both are candidates.
The next step is reverse engineering, not configuration: trace macOS
scaling a frame on t600x (VideoToolbox or `avconvert`) under the m1n1
hypervisor and compare the register writes with the driver's.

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
