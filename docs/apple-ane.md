# M1 Max Neural Engine: explicit-load H13 driver

**Status:** builds as a DKMS package on the plus8 kernel sources. A normal
one-shot boot verified the disabled path and rejection of an older loader
tree. **Active operation of the release package is not yet qualified.**
The earlier private-kernel demonstration is separate from this result.

## Which device tree matters

0070 describes the die-local engine, the three DARTs and six SET/BASE power
controllers. 0071 enables them on the 14-inch M1 Max MacBook Pro (J314c)
and gives each bank a dedicated compatible with no fallback. References
to the already-labelled `ps_ane_sys_cpu` make dtc assign its phandle.
The kernel DTB has the `0x1c000` PMGR range required for those controllers.

On Fedora Asahi, the kernel installs DTBs under
`/usr/lib/modules/<release>/dtb/apple`. The `update-m1n1` tool takes the
configured `DTBS` set, concatenates the trees after m1n1 and appends the
compressed, DT-less U-Boot. At boot m1n1 selects a board tree and applies
machine-specific fixups; U-Boot/EFI hands the resulting tree to Linux.
Selecting a different kernel in GRUB does not redo that step. If
`M1N1_UPDATE_DISABLED=1`, even running the update tool leaves stage 2 alone.
Do not substitute a raw packaged DTB at GRUB: it lacks the loader's
runtime fixups and reservations. Neither this package nor its DKMS build
updates the ESP. There is no early-FDT patch or kernel command-line switch.

## Enable on a suitable test system

Use a recoverable J314c boot with a matching stage-2 tree, a 16 KiB-page
kernel including 0070–0072, and matching kernel-devel. Install `apple-ane`
and follow the [DKMS steps](../packages/apple-ane/README.md). Check the
**live** tree first, e.g. under `/sys/firmware/devicetree/base/soc`:
`npu@285c04000` must be available and the three `iommu@2858…` nodes must
each have only `apple,t6001-ane-dart` as their compatible.

`sudo modprobe apple-ane enable=1` registers the client and requests the
explicit-load DART companion. With no enable parameter it returns `ENODEV`.
Neither driver has an OF module alias. Check that `/dev/accel/accel0`
appears and the kernel log shows **all three banks admitted and attached**;
module insertion alone does not prove a successful probe.

0072 limits Linux to SID 0 on each bank and SID 15 on the middle bank:
four owned streams, **44 others**. Before any stream programming it checks
the banks for valid TTBRs, lock, busy command, pending fault, foreign
bypass and foreign remap into an owned table. It logs the enable, control
and TTBR validity state without table addresses. The whole set must pass.
Scoped attach uses direct translation, shared roots, masked invalidation
and a read/modify/write of stream enables. The acknowledged, rate-limited
fault interrupt is the ordinary DART handler. No bank reset or foreign
stream teardown is needed.

The active providers stay powered and resident until restart. System suspend
after opt-in is unsupported. The raw command interface requires a trusted
client, `CAP_SYS_RAWIO` and exclusive open. Do not force removal after a
timeout: the client pins outstanding mappings when completion is unknown.

## SID 15 and provenance

On the private test kernel, each multiply or add produced one middle-bank
SID 15 fault at IOVA `0x7f100000`. Giving it SID 0's root changed
`NO_TTBR` to `NO_PMD`. One 16 KiB RW page cleared the fault: all 12 jobs
were exact, and neither the pattern nor zero fill changed after any job.
The known fault direction bit indicated a read; width and purpose remain
unknown. The package reserves the address in `drm_mm` and backs it with a
private zeroed page in the ANE domain; it exposes no debug page interface.

See [DT interface facts and sources](ane-device-tree.md). Public
[m1n1 ANE code](https://github.com/AsahiLinux/m1n1/blob/c15429e2f54589f38f1028632b3363390c13c0df/proxyclient/m1n1/fw/ane.py)
and [eiln/ane](https://github.com/eiln/ane/blob/0dcea9976fae0b500a236a62fca69cd4d39f0809/ane/src/ane_drv.c)
support a shared first translation root on the three banks; neither
specifies this read target. The bank/engine register windows and IRQs were
cross-checked against J314c interface descriptions; the narrow engine
window/SET hierarchy follow the credited H13 port. The IOVA comes from
hardware fault reports. No firmware or restore-tree data is shipped.

## Qualification

| Test | Result |
|---|---|
| Build from plus8 sources with the plus7 16K config and trial watchdog | Kernel, modules and DTBs built. Rebuilt binary RPM from SRPM; DKMS installed `apple-ane/0.5.14.2` into the matching module tree. |
| Compiled J314c base tree | CPU-domain phandle resolves; all four stream specifiers, dedicated masks, six SET/BASE nodes and PMGR size verified. Other boards do not enable the engine. |
| Normal one-shot, packaged form | No early tree injection. Modules absent by default. Installed DTB correct, but inherited DT had no ANE, no middle DART or CPU-domain phandle, and PMGR size `0x4000`. Default and `enable=1` requests both returned `ENODEV`. **0 ANE jobs; no gate or sustained-run result.** |
| Other devices on packaged boot | Hardware Vulkan passed 3,282 checked affine inferences in the timed block. AVD lacked firmware, as on the default boot; no AVE endpoint, only the ISP camera video node. Codec functionality was not qualified. |
| Disabled idle | 80 SMC samples over 20 s per boot: 5.10 W before, 8.02 W packaged, 8.22 W after return. Different kernels/uptime, and the live tree lacked the feature. These readings do **not** establish unchanged idle power with the feature present. |
| Earlier private plus7 trial only | 503,052 completions with zero fault IRQs; 102.4/106.8 µs ANE p50/p95 on a resident 64-feature fp16 affine layer. See [lab measurements](apple-ane-lab.md). |

Before active release qualification, provision a **separately recoverable
stage 2 with the new board DT**, leaving a known-good boot path independent
of it. Then repeat the full admission logs, six bit-exact padded outputs,
at least 100,000 fault-free jobs, matched disabled idle and post-run GPU,
AVD and AVE checks with working codec firmware. No such persistent boot
change is part of the kernel package.

T6002 needs dual-die domain and stream validation; T8103 and T8112 need
their own engine/power contracts and model tests. Other T6001 boards are
not enabled until tested. This is a downstream experiment; no submission
to Asahi Linux or mainline has been made.
