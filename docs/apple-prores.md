# Apple Silicon ProRes engine: research notes

Status: research only. No driver exists, and nothing here has been run on hardware.
Written 2026-12 for a possible Linux driver on t600x (M1 Pro/Max/Ultra).

## Summary

- Apple's ProRes engine (ADT device type `apr`) is in M1 Pro, M1 Max and M1 Ultra, and in
  later SoCs including M2 (t8112). M1 (t8103) has none.
- Engines per SoC: t6000 one, t6001 two, t6002 four (two per die), t8112 one.
- Apple markets it as hardware ProRes encode and decode.
- There is no coprocessor and no firmware. The block is driven by MMIO registers plus a
  descriptor ring in memory, behind its own DART.
- In April 2022 m1n1 gained:
  - a partial register map (`proxyclient/m1n1/hw/prores.py`);
  - a hypervisor tracer (`proxyclient/hv/trace_prores.py`);
  - an experiment (`proxyclient/experiments/prores.py`) that **encodes** one 1920x1080
    4:2:2 frame to a valid ProRes 422 frame (FFmpeg decodes it).
- **Decode has never been looked at publicly.** Only the encode descriptor format
  ("EncodeNotRaw", 0x180 bytes) is known. The m1n1 tracer notes "there are other descriptor
  types".
- No Linux driver exists anywhere that we could find. Asahi's feature table lists the ProRes
  codec as "TBA" (no active work).
- Upstream V4L2 has no ProRes fourcc. A driver would need new uAPI.
- Recommendation: do not prototype. Decode, the useful direction for imports, needs new
  reverse engineering. Encode is partly understood, but there are few Linux users for it. Both
  need uAPI that doesn't exist yet. Software or Vulkan ProRes in FFmpeg is the practical path
  today.

## Which SoCs have it

Derived from public macOS restore-image DeviceTrees: j314c (M1 Max, t6001), j375d (M1 Ultra,
t6002), j413 and j473 (M2, t8112). Builds 22G74 (macOS 13.5) and 26B131. The two builds agree.

| SoC | nodes | compatible | pmgr power state |
|---|---|---|---|
| t6001 (M1 Max) | apr0 | `apr,a0` | `SCODEC` |
| t6001 (M1 Max) | apr1 | `apr,a1` | `PRORES` |
| t6002 (M1 Ultra) | apr0, apr1 (die 0), apr2, apr3 (die 1) | `apr,a0`, `apr,a1`, `apr,a2`, `apr,a2` | per die, as t6001 |
| t8112 (M2) | apr | `apr,c0` | `SCODEC` |

- t6000 (M1 Pro): the Asahi `t6000.dtsi` deletes `pmp_report_prores` (and `msr1`), so the
  `PRORES` engine (apr1) is absent and only the `SCODEC` one (apr0) is left. That fits Apple's
  "one ProRes engine" for M1 Pro and two for M1 Max.
- In Apple's power naming, the first engine is "SCODEC" ("scodec" in the Asahi pmgr trees) and
  the second is "PRORES". The PMP nub lists them as DVFS agents `SCODEC0` and `SCODEC1` (slots
  13 and 20 on t6001).
- On t8112 the `apr` node has two IRQs and a `bw_req_interrupt` function. Its second register
  range is 0x4000 long, against 16 MiB on t600x.

## Interface (t6001)

Addresses are CPU physical addresses after `arm-io` range translation. These were checked
against the MSR scaler, whose ADT address matches the Asahi tree.

| node | reg | AIC IRQ (die 0) | power gates (pmgr) |
|---|---|---|---|
| apr0 | 0x311000000 +0x4000; 0x310000000 +0x1000000 | 1482 | SCODEC-V, SCODEC-SOC-VNOM, SCODEC-SOC-VMAX |
| dart-apr0 | 0x311008000 +0x4000 | 1479 | SCODEC-DART |
| apr1 | 0x489000000 +0x4000; 0x488000000 +0x1000000 | 1514 | PRORES-V, PRORES-SOC-VNOM, PRORES-SOC-VMAX |
| dart-apr1 | 0x489008000 +0x4000 | 1511 | PRORES-DART |

- On t6002, die 1 has the same layout at +0x2000000000 (apr2 0x2311000000, apr3
  0x2489000000). Its IRQs are 5578 and 5610 in ADT numbering, which is die-1 AIC IRQs 1482
  and 1514. The DARTs follow the same pattern.
- The meaning of the second region (16 MiB) is unknown. The m1n1 register map uses only the
  first region (+0x0000..+0x1a00).
- DART: `dart,t8110` (Linux `apple,t8110-dart`), SID 0, 16 KiB pages, `vm-base` 0x4000, about
  64 GiB VM, flagged `real-time` and `clamp-tlimits`. The m1n1 work tested 36-bit IOVAs. The
  DART has an `ioa-parent` (0x304000000 / 0x482000000).
- Power: the `-V`, `-SOC-V*` and `-DART` entries are no-PS (virtual) pmgr devices.
  - apr0's real parent is `SCODEC`: PS register 0x28e080230, the existing Asahi `ps_scodec`
    (`power-controller@230`, parent `ps_afnc1_lw0`).
  - apr1's is `PRORES`: 0x28e68c000, Asahi `ps_prores` (`power-controller@c000`, parent
    `ps_afnc4_lw0`).
  - With the PMP: `pmp_report_scodec` (`report@14`) and `pmp_report_prores` (`report@24`).
    Both exist in the tree, disabled.
- Reset: `function-device_reset` uses the pmgr ARST function, with ids 0x30 (apr0) and 0x174
  (apr1). Linux's pmgr-pwrstate reset on the PS domain is the likely equivalent. This is
  untested.
- The nodes carry no firmware, ASC or mailbox properties, and `apr` has no child nodes. So
  there is no coprocessor.

### Programming model (from m1n1, 2022)

- Registers: `MODE` +0x008 (4 bits), `IRQ_ENABLE` +0x00c (2 bits), `IRQ_STATUS` +0x010
  (write-1-to-clear in the experiment), status words read by the macOS interrupt handler
  (+0x014, +0x018, +0x01c, +0x03c, +0x044), and the descriptor ring: `DR_SIZE` +0x100,
  `DR_ADDR_LO/HI` +0x104/+0x108, `DR_HEAD` +0x10c (bit 24 possibly a wrap flag), `DR_TAIL`
  +0x110.
- Tunables: about 45 masked writes into +0x114..+0x374 before use. The experiment applies
  them as constants. Their source and meaning are not documented; they aren't in the `apr`
  ADT node.
- Quantisation matrices are registers: luma and chroma for each profile (Proxy, LT, 422,
  HQ, and a fifth table called "EHQ") at +0x800..+0x1280. There is also a DC quantisation
  scale table at +0x1800 (112 words) that "doesn't seem to accept writes".
- Job submission: write a descriptor at the ring tail and advance `DR_HEAD` by its size.
  Completion raises `IRQ_STATUS`; the experiment polls it. A 0x180-byte encode descriptor
  holds:
  - flags (chroma format 4:2:2/4:4:4, input bit depth 8/16, alpha enable and depth, tiling);
  - output IOVA and maximum size;
  - surface sizes, strides, and luma/chroma/alpha IOVAs, plus per-plane "tile header" IOVAs
    (probably for Apple's compressed or tiled surfaces);
  - a ProRes frame header template (SMPTE RDD 36 fields: colour primaries, transfer, matrix,
    alpha type);
  - slice size, quantisation index and table selection;
  - about 30 unknown words, kept at traced values.
- The output is a complete ProRes frame (`icpf` box). The experiment wraps it in a hand-built
  QuickTime container for checking.
- Unknown: how to size the output buffer; the bit-depth encodings (10/12/16?); the 4:4:4 and
  alpha paths beyond the flag bits; `MODE`; ring wrap; error reporting; rate control (two
  fields "might be a target bitrate"); and everything about decode.

## Prior art

| what | where | state |
|---|---|---|
| m1n1 register map | [`proxyclient/m1n1/hw/prores.py`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/m1n1/hw/prores.py) | 2022, partial; register bitmasks from a write/read sweep |
| m1n1 encode experiment | [`proxyclient/experiments/prores.py`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/experiments/prores.py) | encodes one 1080p 4:2:2 8-bit frame on apr0, polled |
| m1n1 hypervisor tracer | [`proxyclient/hv/trace_prores.py`](https://github.com/AsahiLinux/m1n1/blob/main/proxyclient/hv/trace_prores.py) | dumps registers, the ring and encode descriptors (encode only) |
| Linux driver | none | none |
| Asahi feature table | [M1 series feature support](https://asahilinux.org/docs/platform/feature-support/m1/) | "ProRes Codec: TBA" |
| macOS | `com.apple.driver.AppleProResHW` kext (public kext listings), used by VideoToolbox | proprietary |
| Apple | [M1 Pro/Max announcement](https://www.apple.com/newsroom/2021/10/introducing-m1-pro-and-m1-max-the-most-powerful-chips-apple-has-ever-built/), [Macworld on ProRes engines](https://www.macworld.com/article/559816/prores-codecs-apple-silicon-mac-performance.html) | M1 Max has two ProRes encode/decode engines |
| Bitstream spec | SMPTE RDD 36 (ProRes) | public |
| FFmpeg software | `prores` decoder; `prores_ks` and `prores_aw` encoders | mature; NEON-optimised decode |
| FFmpeg Vulkan | [ProRes Vulkan decoder (GSoC 2025)](https://averne.github.io/posts/250728_gsoc-25-implementation/gsoc-25-implementation.html); [Vulkan ProRes RAW](https://phoronix.com/news/ffmpeg-prores-raw-vulkan) | compute-shader decode on any capable Vulkan driver |

## What a Linux driver would need

- **uAPI:** no upstream V4L2 fourcc exists for ProRes. `include/uapi/linux/videodev2.h` has
  `JPEG` and `MJPEG` but no `PRORES` or `APCN`/`APCH`-style codes. ProRes is intra-only (every
  frame is independent), so the simplest model is a stateful-style mem2mem codec with one
  compressed frame per buffer, like a JPEG device.
  - A new compressed fourcc is needed (for example `V4L2_PIX_FMT_PRORES`, profile
    signalled in the frame header or a control).
  - Controls for encoder profile (Proxy/LT/422/HQ/4444/4444 XQ) and quantisation.
  - Raw formats: 8-bit `NV16`/`NV24` exist. ProRes is usually 10/12-bit 4:2:2 or 4:4:4 with
    optional 16-bit alpha. V4L2's high-bit-depth 4:2:2/4:4:4 semi-planar coverage is thin, so
    some raw fourccs may need adding too. Expect upstream uAPI discussion.
  - A stateless API doesn't fit: there is no inter-frame state, and the hardware parses
    (decode) or writes (encode) the frame header itself, at least for encode.
- **Kernel structure:** like the Apple MSR driver, but with a descriptor ring instead of
  register-only jobs. Needed: ring management, IRQ completion, runtime PM on `ps_scodec` /
  `ps_prores` (or the PMP reports), the tunables at power-up, and scheduling across 1-4
  instances.
- **DT:** new `apple,t6000-prores` (or `-apr`) nodes and a binding. The DARTs are
  `apple,t8110-dart`. t6000 drops apr1.
- **Userspace:** FFmpeg has no V4L2 path for ProRes (`v4l2m2m` covers H.263/H.264/HEVC/MPEG/
  VP8/VP9), and neither does GStreamer. Both would need new wrappers once a fourcc exists.

## Reverse-engineering path

All of this needs a machine running macOS under the m1n1 hypervisor (`hv/trace_prores.py`
plus DART tracing). The same machine is down for Linux use while that runs.

1. **Decode (most of the missing work).** Trace macOS while it plays and transcodes ProRes:
   - `ffmpeg -hwaccel videotoolbox -i in.mov -f null -` with ProRes 422 Proxy/LT/422/HQ and
     4444/4444 XQ sources (FFmpeg itself can make test clips with `prores_ks`);
   - `avconvert` from ProRes to H.264;
   - QuickTime Player playback.
   Record the decode descriptor type and layout, the output surface formats (Apple may write
   compressed or tiled surfaces, the "tile header" pointers), and how bit depth and alpha are
   chosen.
2. **Encode completeness.** Use `ffmpeg -c:v prores_videotoolbox -profile:v <n>` (FFmpeg's
   VideoToolbox ProRes encoder) and `avconvert --preset PresetAppleProRes422LPCM` /
   `PresetAppleProRes4444LPCM`, with 8/10/16-bit and alpha inputs, odd sizes, and the second
   engine (apr1) concurrently. Record the tunables' origin, output sizing and errors.
3. Replay each finding with the m1n1 proxy (`experiments/prores.py` extended to decode)
   before any kernel work.

## Risks

- Decode is entirely unknown. It may need surface formats (Apple tiled or compressed) that
  Linux consumers can't use without a conversion step (MSR could do that conversion).
- New uAPI (codec fourcc, possibly high-bit-depth raw formats) means long upstream review,
  and there would be no userspace to show at merge time.
- The tunables may differ per SoC or per die, and their source is unknown.
- The DART is `real-time` with an IOA parent, so its fabric/QoS setup may differ from what
  `apple-dart` does today.
- The PMP DVFS slots (SCODEC0/1): performance without a vote is unknown.
- Benefit is narrow: ProRes is an editing intermediate. FFmpeg's software decoder is
  multi-threaded and runs well above real time for 1080p/4K on M1 Max-class CPUs (not
  measured here), and Vulkan decode exists.

## Effort estimate

| step | estimate |
|---|---|
| decode RE (hypervisor traces, notes, proxy replay) | 4-8 weeks |
| encode completion (profiles, bit depths, alpha, sizing, errors) | 2-3 weeks |
| uAPI proposal (fourccs, controls) and discussion | months, open-ended |
| kernel driver (ring, IRQ, PM, DT, multi-instance) | 4-6 weeks after RE |
| FFmpeg/GStreamer wrappers | 2-4 weeks |

Total: roughly 4-6 months of focused work before anything is usable, most of it RE and uAPI.

## Recommendation

Do not prototype now. The interface is not understood well enough: encode is partly mapped
and decode not at all, and a driver couldn't be used without new V4L2 uAPI and new userspace.
For ProRes imports on Linux, use FFmpeg's software decoder, or its Vulkan decoder once Vulkan
compute on Asahi is good enough for it. Revisit only if decode is traced first in m1n1. If
media offload work is wanted, the JPEG engine is the better first target (see the JPEG notes).
