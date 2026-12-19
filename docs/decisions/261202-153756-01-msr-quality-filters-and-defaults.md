# MSR: own Lanczos filter tables, t8112 defaults, bring-up switches kept

Date: 2026-12-02 (UTC). Status: decided (agent), for the owner's review.

## Context

On an M2 (t8112) the MSR works with the Asahi driver's register programming
once its power domains are attached, but the output was poor (38 dB PSNR at
1080p to 720p against a software scaler; 1:1 NV12 copies altered the chroma):
the driver's filter tables held a single centre tap. On t600x jobs still time
out; a static reading of the platform driver gave a list of set-up steps this
driver does not perform.

## Decision

- Replace the old power-domain patch (attach the list) with one that attaches
  the domains and links them itself, plus module switches for the platform's
  set-up steps (`ase_power`, `dma_tunables`, `macos_irq`, `id_latch`).
  Defaults are the configuration that works on t8112 (`ase_power=1`, the rest
  off); the switches stay for t600x bring-up.
- Generate our own Lanczos-3 filter tables (`gen-msr-filters.py`, committed
  with its output `msr-filters.h`) in the hardware's format instead of using
  the platform's tables; only the format and sampling rules are taken from the
  platform driver and from measurement. `quality=1` by default, switchable at
  run time against the old behaviour.
- Keep chroma native for YUV to YUV, as the platform does; accept co-sited
  chroma for RGB output (the hardware upsampler is fixed to it).

## Why

- Measured on t8112: NV12 1080p to 720p 38 -> 62-63 dB, to 640x360 30-32 ->
  51-52 dB, 1:1 copies bit-exact, about 1.5x faster for scaled NV12.
- Generated tables are reviewable and changeable (the design is in the
  script); no platform coefficient data is needed.
- Run-time switches let one boot compare old and new and test t600x steps one
  at a time, without rebuilding.

## Owner decision (2026-12-02)

- The power-estimator switch (`dpe`: start/stop sequence and per-event
  weights of the node's `dpe` range) is not in the public package; it stays
  in private lab material. It may be revisited if the M1 Max bring-up needs it.
- The DMA cache hints and tunables stay (register values recorded as interface
  facts with their provenance; off by default).

## Update (2026-12-03)

- The M1 Max session tried every switch, alone and combined, and a private
  lab build with the power-estimator programming: no job completed. The
  estimator programming is therefore not revisited for the package.
- t600x is marked unsupported: the driver binds `apple,t6000-msr` only with
  `t600x=1`, and the overlay service acts on t8112 only.

## Update (2026-12-18)

- The t600x cause was the DART's type in the device tree, not the driver's
  set-up steps ([apple-msr.md](../apple-msr.md#t600x-m1-promax)). It works on
  one M1 Max with the defaults above.
- t600x stays opt-in (`t600x=1`, no overlay service): one machine was
  tested, and with a 7.3 boot tree that lacks 0080 and 0082 jobs still time
  out.
