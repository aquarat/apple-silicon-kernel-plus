# M1 Max Neural Engine: historical H13 lab qualification

For the current package, see [apple-ane.md](apple-ane.md).

This is a C port of the H13 `ane.ko` from
[omarchy-ane v0.5.14](https://github.com/joshuaswarren/omarchy-ane/tree/7a8963096b49409a6a38c7df3358bccd457ab368/ane),
from Eileen Yoon's Linux [ANE driver](https://github.com/eiln/ane). Its
repository is MIT; individual kernel files retain their SPDX notices.
See the [source decision](decisions/261202-121905-01-ane-driver.md),
[DT and provenance](ane-device-tree.md) and [build instructions](../packages/apple-ane/README.md).
It is out of tree; there is no upstream submission.

**Fault-free H13 inference verified for the 64-feature affine fixture with
the opt-in scratch mapping.** The C port built with `W=1` against Fedora Asahi
7.3.4 16K kernel development trees. The RPM contains sources only. The DT
patch disables the new consumer, DARTs and SET domains.

In the initial shared-table test, middle-bank SID 15 shared the ANE paging root.
All six jobs produced exact results, but each generated one acknowledged
`NO PMD FOR IOVA` fault at `0x7f100000`. See the
[current packaging and qualification status](apple-ane.md).

With a private RW page at the fault address, two six-job suites passed
with zero changed scratch bytes and zero fault IRQs. In the matched
resident benchmark the ANE ran 10,438 inferences/s (p50/p95
102.4/106.8 µs) at 878.4 µJ gross and 76.2 µJ above estimated idle
per inference. The CPU was faster for this tiny layer.

A separate J314c one-shot kernel booted successfully and observed all three
DARTs. The lab provider uses a dedicated compatible with no generic fallback;
the client now requires it too. All 45 nonzero SIDs had their stream-enable
and translation-enable bits set. On two banks all 16 streams also had remapping
enabled. None of the 192 TTBR slots was valid. This snapshot demonstrates
programmed streams, not current DMA traffic or the owner of those streams.
It **refused the original admission rule** on all three banks. A later
active boot checked all three banks again, found no valid tables and only
identity remap destinations, and attached SID 0. The older boot tree's PMGR
window needed the verified 7.3.4 size to bring the SET domains up. The ANE
returned six exact, fully padded fp16 multiply/add results with six
successful timestamped device completions. The middle DART reported a
SID 15 no-TTBR fault; the qualification stopped before sustained tests.
Those experiments used a private boot tree; the package uses the base DTB.

## Ownership and execution

* Only die 0 of `apple,t6001` with an `apple,t6001-ane` consumer and
  the verified engine range is accepted. H13 relies on initialization done
  by the platform at boot. It has no `request_firmware()` path.
* Attach the five genpd suppliers in DT order. On resume, check the six
  SET/BASE ACTUAL fields using the PMGR's existing regmap. Only after all
  read on may the driver program the queue. PMGR and the existing drivers
  retain ownership of the power gates. There is no raw PMGR write, PMP
  performance vote, CPU frequency boost or runtime recovery power cycle.
* Allocate a fresh paging domain and attach it with `iommu_attach_device`.
  At the pinned kernel this rejects groups containing another device. All
  three DARTs, their register mappings, TLB invalidation and shared fault
  IRQ belong to `apple-dart`. Do not modify a default-domain page table,
  mask the provider interrupt, or remap a fault to a scratch page.
* The ABI-1 client submits the command/weight buffer, bootstrap descriptor
  and tensor GEM handles. The driver holds references, serializes queue 4,
  writes BARs, and accepts completion only after both terminal events, queue
  identity and idle state. It polls the engine: a rise in CPU IRQ count is
  neither necessary nor sufficient evidence of inference.
* `CAP_SYS_RAWIO`, exclusive open and an explicit load parameter are
  required. This is a raw task interface for reviewed local programs; it
  does not validate an arbitrary neural program or provide per-task DMA
  isolation. On timeout, pending mappings and the module remain pinned;
  no further jobs are allowed. Do not force unload, force unbind, remove
  a live overlay or power-cycle shared suppliers on a wedged device.

## What remains to qualify

On a recoverable M1 Max lab machine, start from a separately verified,
nonpersistent DT activation with a known fallback. Confirm the default boot
is unchanged and the expected PMP, GPU and codecs work before proceeding.
Check the three provider devices, group membership, board/SoC, and DRM
name `ane`/ABI 1. Run a source-built H13 graph with changing inputs
and validate all output lanes and padding. Observe matching counts in
`ane_stats`, device timestamps and successful timeline entries.
An error completion also updates counters: counters alone do not count as
success. Run the same client without access to the device and require
failure. Stop on a DART fault, unexpected supplier change, or timeout.

Both the modified driver and enabled DT still need live validation. In
particular, a fault on the three providers' shared interrupt might lock up
the machine before a software timeout can fire. Test with a watchdog and
known-good boot; verify idle power recovery and unrelated accelerators
afterward. Do not infer power savings from published add timings.
