# JPEG and ProRes engines: research documents, no prototype

Date: 2026-12-02 (UTC). Status: decided (agent), for the owner's review.

## Context

Besides the AVD decoder, the AVE encoder and the MSR scaler, t600x SoCs have
two more fixed-function media blocks without a Linux driver: the JPEG codec
(two instances per die) and the ProRes engines (`apr`, one on t6000, two on
t6001, four on t6002). The question was whether to prototype drivers.

## Decision

Write research documents ([apple-jpeg.md](../apple-jpeg.md),
[apple-prores.md](../apple-prores.md)) and do not prototype a driver for
either block now.

## Why

- JPEG: the data path is known from the 2022 m1n1 experiments, but interrupt
  enable/acknowledge, error recovery and many configuration bits are not, and
  a wrong kick sequence faults the bus. Settling that needs m1n1 proxy and
  hypervisor-trace work on a machine booted through m1n1 first. The workloads
  that would use it (photo thumbnailing, NVR snapshots) go through libvips,
  OpenCV or FFmpeg software paths with no V4L2 JPEG support, so a driver alone
  would not be used.
- ProRes: decode has never been traced publicly and encode is only partly
  understood; V4L2 has no ProRes format, so a driver also needs new uAPI and
  new user space. FFmpeg's software and Vulkan ProRes decoders cover imports.

## Consequences

The documents list the next steps (m1n1 re-validation, a JPEG hypervisor
tracer, macOS workloads to trace) and effort estimates, so the work can start
from there if it becomes a goal.
