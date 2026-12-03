# Apple Silicon JPEG codec engine: research notes

Status: research only. No driver exists, and nothing here has been run on hardware.
Written 2026-12 for a possible Linux driver on t600x (M1 Pro/Max/Ultra).

## Summary

- Every Apple Silicon Mac SoC has a fixed-function JPEG encoder/decoder. t600x has two
  instances per die (`jpeg0`, `jpeg1`). t6002 (M1 Ultra) therefore has four.
- The block is programmed directly through MMIO registers behind its own DART. There is no
  coprocessor and no firmware. It is the same class of hardware as the Apple MSR scaler,
  which already has a V4L2 mem2mem driver in the Asahi tree.
- In March 2022 m1n1 gained a register map, a 1000-line notes file and a working
  encode/decode experiment for the M1 Max instance (`proxyclient/m1n1/hw/jpeg.py`,
  `proxyclient/experiments/jpeg.py`, `proxyclient/experiments/jpeg_doc.md`). Baseline
  decode to RGBA, RGB565, YUV 4:2:2 packed and YUV planar works there, with /1, /2, /4 and
  /8 downscaling. So does baseline encode from RGB and YUV with 4:4:4, 4:2:2, 4:2:0 and
  4:0:0 subsampling.
- No kernel driver, out-of-tree driver or device-tree binding exists anywhere that we could
  find. Asahi's feature tables don't list the block.
- Recommendation: do not start a kernel prototype yet. The register interface is understood
  well enough to reproduce the m1n1 experiment, but completion, interrupt and error handling
  are not; the experiment waits a fixed second instead. The typical workloads that would benefit
  (thumbnailing, snapshot encoding) don't use V4L2 today. The next step is cheap hardware work
  in m1n1 (details below), then a V4L2 stateful JPEG mem2mem driver modelled on the MSR driver.

## Which SoCs have it

Derived from public macOS restore-image DeviceTrees: j314c (MacBook Pro 14/16, M1 Max, t6001),
j375d (Mac Studio, M1 Ultra, t6002), j413 and j473 (M2, t8112). Builds 22G74 (macOS 13.5)
and 26B131. Both builds give the same values for each board.

| SoC | instances | compatible | `hw-type` | reg size |
|---|---|---|---|---|
| t6001 (M1 Max) | jpeg0, jpeg1 | `jpeg,t6000`, `jpeg,s5l8920x` | `a0103` | 0x8000 |
| t6002 (M1 Ultra) | jpeg0-1 (die 0), jpeg2-3 (die 1) | same | `a0103` | 0x8000 |
| t8112 (M2) | jpeg0, jpeg1 | `jpeg,t8101`, `jpeg,s5l8920x` | `e0008` | 0x4000 |

- t6000 (M1 Pro) uses the same t600x die. We had no t6000 tree to check; the Asahi t600x
  device tree keeps `ps_jpg` on t6000.
- t8103 (M1) was not in the input set. The Asahi `t8103-pmgr.dtsi` has a `ps_jpg` power
  domain, so the block is present there too.
- The `s5l8920x` fallback goes back to the first iPhone SoCs. The register block identifies
  itself in ASCII at +0x10e0 as `SHIKINO KJN-7GI 0001` (m1n1 notes), which suggests licensed
  third-party IP. On the M1 Max, the HWREV register (+0x188) reads `0xd1013`.

## Interface (t6001)

Addresses are CPU physical addresses after `arm-io` range translation. The MSR scaler's ADT
address `0x40b000000` matches the Asahi t600x tree, which confirms the translation.

| node | reg | AIC IRQ (die 0) | power gates (pmgr) |
|---|---|---|---|
| jpeg0 | 0x409000000, 0x8000 | 1076 | JPG0-V, JPG-SOC-VNOM, JPG-SOC-VMAX |
| dart-jpeg0 | 0x409004000, 0x4000 | 1077 | JPG0-DART |
| jpeg1 | 0x409008000, 0x8000 | 1081 | JPG1-V, JPG1-SOC-VNOM, JPG1-SOC-VMAX |
| dart-jpeg1 | 0x40900c000, 0x4000 | 1082 | JPG1-DART |

- The DART sits inside the codec's 0x8000 window, at +0x4000. That window overlaps the DART
  node's reg, so a driver must map only the codec part, or the binding must split the range.
  The m1n1 register map ends at +0x2fff (RST log), so +0x0000-0x3fff is enough.
- DART: compatible `dart,t6000`, one SID (`sids = 1`), 16 KiB pages. Linux's `apple-dart`
  already handles `apple,t6000-dart`. On t8112, the JPEG DARTs are `dart,t8110`.
- Power: all `-V`, `-SOC-VNOM`, `-SOC-VMAX` and `-DART` entries are no-PS (virtual) pmgr
  devices whose parent is the real power state `JPG`. That is pmgr PS register 0x28e580390,
  the existing Asahi `ps_jpg` (`power-controller@390`, parent `ps_afr`). One domain feeds both
  instances. A driver only needs `power-domains = <&ps_jpg>`. With the PMP running, that
  becomes `<&pmp_report_jpg>` (`report@13`, present in the tree but `status = "disabled"`).
- The ADT has no `function-device_reset` for jpeg on t600x. Reset is done by register: the
  m1n1 sequence writes MODE values 0x100 and 0x13e, sets defaults, writes 0x17f, polls
  +0x1004, then writes 0x143.
- `clock-ids = <354 355>` are perf/clock references. They aren't needed to power the block on.
- PMP: the PMP nub's soc-device list in the ADT names `JPEG0` as a DVFS agent (slot 12 on
  t6001). When the PMP manages SoC DVFS, the JPEG engine may run at a low SoC voltage/clock
  unless a vote is made. This is untested.

### Register programming model (from m1n1, 2022)

From `proxyclient/m1n1/hw/jpeg.py` and `experiments/jpeg_doc.md` (GPL-2.0-or-later since
m1n1's 2026 relicensing):

- Everything is in registers. There are no command buffers or descriptors. One job runs at a
  time: set geometry, formats, IOVAs, tables and flags, then write 1 to +0x0000 and +0x1004.
- Input/output: `INPUT_START1/2`, `INPUT_END`, `OUTPUT_START1/2`, `OUTPUT_END` are 32-bit
  IOVAs. Two planes are supported. 32-bit IOVAs are enough for this DART.
- Decode: the hardware parses the JFIF stream itself, including DQT and DHT. The host parses
  SOF0 only to size the surface and choose the subsampling mode. Supported in the experiment:
  baseline 8-bit, one or three components, 4:4:4, 4:2:2, 4:2:0, 4:1:1 and 4:0:0. Output
  formats: BGRA/RGBA 8888, RGB565 (dithered), YUV 4:2:2 packed (both orders), and YUV
  4:4:4/4:2:2/4:2:0 two-plane. 10-bit output modes are listed by "the driver" but don't work.
  Progressive, arithmetic-coded and 12-bit JPEG were not tried; expect them to be unsupported.
- Encode: input RGB888, RGB565, RGB101010, 10-bit YUV 4:4:4 packed, 8-bit YUV 4:2:2 packed,
  or YUV planar. A colour-space matrix (`MATRIX_MULT`, 11 entries) converts RGB to YCbCr.
  Output subsampling is 4:4:4, 4:2:2, 4:2:0 or 4:0:0, with restart intervals (`RST_INTERVAL`
  plus an RST log). The hardware writes the JFIF headers (SOI, DQT, SOF0, DHT, SOS, EOI), and
  a flag suppresses them. `COMPRESSED_BYTES` (+0x1020) returns the output size. Quantisation
  tables live at +0x1100 (64 words). Their layout (zig-zag or not) is unconfirmed. Huffman
  table selection (+0x1010) is only partly understood.
- `STATUS` (+0x24) bits: done, timeout, read/write/codec buffer overflow, macroblock error, AXI
  error, unknown bit 7. `TIMEOUT` (+0x184) has unknown units.
- Open questions:
  - Interrupt enable and acknowledge are not known. The experiment sleeps one second instead
    of waiting for the IRQ.
  - The meaning of `MODE` and of about 60 one-bit registers that the macOS driver sets.
  - The tiled surface formats (+0x124..+0x12c).
  - The edge-pixel registers, which seem to have no effect.
  - Writing the kick register with the wrong `MODE` faults (an SError on Linux).
  - Whether jpeg1 or the t8112 (`hw-type e0008`) version differ.

## Prior art

| what | where | state |
|---|---|---|
| m1n1 register map | [`proxyclient/m1n1/hw/jpeg.py`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/m1n1/hw/jpeg.py) | 2022, M1 Max |
| m1n1 encode/decode experiment | [`proxyclient/experiments/jpeg.py`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/experiments/jpeg.py) | working baseline encode and decode over the m1n1 proxy, polled |
| m1n1 register notes | [`proxyclient/experiments/jpeg_doc.md`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/experiments/jpeg_doc.md) (also in [Debian's m1n1 source](https://sources.debian.org/src/m1n1/1.5.2-2/proxyclient/experiments/jpeg_doc.md)) | per-register notes; many registers "not understood yet" |
| m1n1 hypervisor tracer | none for JPEG (there is one for ProRes, `hv/trace_prores.py`) | to be written |
| Linux driver | none (no `apple,*-jpeg` compatible in the Asahi tree or upstream) | none |
| Asahi feature table | [M1 series feature support](https://asahilinux.org/docs/platform/feature-support/m1/) | JPEG not listed |
| macOS | `com.apple.driver.AppleJPEGDriver` kext (visible in public kext listings), used by ImageIO/VideoToolbox | proprietary |

## What a Linux driver would need

- **uAPI:** a V4L2 stateful mem2mem JPEG codec using the existing `V4L2_PIX_FMT_JPEG` fourcc.
  No new uAPI is needed. Encode and decode can be one video device each, or one device
  switching by format, as `mtk_jpeg`, `mxc-jpeg` and `s5p-jpeg` do. The kernel's
  `v4l2-jpeg` helpers parse headers for buffer sizing. Encode quality goes through
  `V4L2_CID_JPEG_COMPRESSION_QUALITY` (driver-generated quantisation tables) and
  `V4L2_CID_JPEG_RESTART_INTERVAL`. Raw formats map onto `NV12`/`NV16`/`NV24`, `YUYV`/`UYVY`,
  `RGB565`, `ABGR32`/`ARGB32` (and `XBGR32`), and `GREY`. Decode-time /2-/8 scaling could
  be exposed with the selection or compose API, or left out at first.
- **Kernel structure:** like `drivers/media/platform/apple/msr` (register-programmed M2M,
  `vb2_dma_contig`, IRQ completes the job, runtime PM, first-instance-only probing until
  multi-core scheduling exists). A JPEG driver could schedule both instances from one video
  device.
- **DT:** new nodes `jpeg@409000000` and `jpeg@409008000` with
  `compatible = "apple,t6000-jpeg"`, their DARTs (`apple,t6000-dart`, `#iommu-cells = <1>`),
  `power-domains = <&ps_jpg>` (or the PMP report), and AIC IRQs as above. On t6002, die 1
  uses `DIE_NODE()` with the same offsets and IRQs. A new binding YAML is needed.
- **PMP:** with the PMP on, report the domain through `pmp_report_jpg`, and possibly vote
  in the JPEG0 DVFS slot while jobs run.
- **Userspace:** GStreamer `v4l2jpegdec` and `v4l2jpegenc` work with stateful V4L2 JPEG
  devices. FFmpeg's `v4l2m2m` wrappers cover video codecs, not JPEG, as far as we know.
  libjpeg-turbo, libvips/sharp and OpenCV have no V4L2 path.

## Reverse-engineering path

Everything here needs a machine booted through m1n1. On a machine that does other work, that
means scheduled downtime.

1. Re-run `experiments/jpeg.py` on t6001 to confirm the 2022 results on current m1n1
   (`--jpeg jpeg1` too). Then add IRQ observation: check the AIC 1076 pending state, and
   read candidate status and ack registers (+0x0c, +0x20 and +0x24 are named by the notes as
   read or written "after an interrupt occurs").
2. Write a `hv/trace_jpeg.py` (`ADTDevTracer` on `/arm-io/jpeg0` and `jpeg1`, with a DART
   tracer, like `trace_prores.py`). Then boot macOS under the m1n1 hypervisor and run:
   - `sips -s format jpeg in.png --out out.jpg` (encode) and `sips -s formatOptions 50 ...`
     (quality → quantisation tables);
   - `sips -Z 256 big.jpg --out thumb.jpg` and `qlmanage -t` (decode with downscale,
     thumbnailing);
   - 4:2:0, 4:2:2 and 4:4:4 inputs, odd sizes (edge registers), restart-marker files, and a
     corrupt file (error path);
   - a progressive JPEG, to see whether macOS uses the hardware at all.
   macOS may decode small images in software, so use large (12 MP and up) images.
3. From the traces, write down IRQ enable/ack, completion, the Huffman table registers and
   the timeout units. Only the register sequence and values go into the driver; no Apple code
   or data.

## Risks

- A wrong kick sequence faults the bus (an SError on Linux). Validate every geometry in the
  driver, and keep the first tests behind the m1n1 proxy.
- IRQ handling is still unknown. A driver without it would have to poll, which is
  acceptable for a prototype only.
- Coverage: baseline only. Progressive JPEGs, which are common from phones and the web,
  would still need software decode, so userspace needs a fallback.
- Benefit: libjpeg-turbo with NEON already decodes a 12 MP baseline JPEG in tens of
  milliseconds on one M1 core. The gain is CPU offload and power, not new capability.
- Hardware variants (`a0103` vs `e0008`) may need per-SoC data. This is not tested.
- PMP interaction: low clocks without a vote. The domain must be reported when the PMP is on.

## Effort estimate

| step | estimate |
|---|---|
| m1n1 re-validation and IRQ/ack discovery (proxy) | 2-4 days with hardware access |
| hypervisor tracer plus macOS traces and notes | 1 week |
| V4L2 stateful driver, decode only, one instance, DT and binding | 2-3 weeks |
| encode, quality control, second instance, PMP report and vote | 2-3 weeks |
| upstream-quality (v4l2-compliance, fluster-style tests, review) | 1-2 months more |

## Recommendation

Do not prototype a kernel driver now. The interface is understood for the data path, but not
for interrupts, error recovery or the many configuration bits that the macOS driver sets, and
the useful workloads would need userspace changes too:

- Photo-library thumbnailers use libvips/sharp.
- NVR snapshot encoding uses OpenCV/FFmpeg software paths.

If JPEG offload becomes a goal, start with the two m1n1 steps above. They are short, need no
kernel work and settle the unknowns. Then write the driver against the MSR template. Of all the
Apple media blocks without a Linux driver, JPEG is the cheapest to support.
