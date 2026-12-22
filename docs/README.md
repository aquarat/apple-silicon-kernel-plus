# Documentation

## Patch and package documents

Every patch this repository carries, and every package that changes
someone else's code, has a document here: what it does, why (the problem
and the evidence), the design and its alternatives, how it was tested and
what was measured, known limitations, the hardware it applies to, its
upstream status and provenance, and the pull requests. New patches come
with one ([CONTRIBUTING.md](../CONTRIBUTING.md)).

The documents are named by topic, not by patch number: numbers change when
a series is rebased or renumbered, and then only the tables below need
updating.

They live in `docs/`, beside the existing KVM documents, rather than next
to the patches: `packages/*/patches/` are build inputs (the kernel SRPM
applies `patches/*.patch` in name order, `scripts/rebase-avd.sh` reads the
AVD patches), a series that spans several packages (the PMP requests and
apple-ave, the APCIEC patches and their udev rule) has one natural place
here, and links between documents stay short.

### Kernel (`packages/kernel/patches/`)

The current patch set is that of 7.3.8 `plus4`: the patches of 7.3.7 `plus5`,
five fixes from 7.3.9 (0090-0094, `plus2`), the t600x MSR DARTs' type
(0082, `plus3`) and the opt-in AMX context (0100, `plus4`); that rebase (pins, what Asahi changed, checks) is in
[kernel-7.3.8-rebase.md](kernel-7.3.8-rebase.md). What the rebase from 7.3.4
to 7.3.7 changed (pins, release ordering, the dropped 0040, configs, checks) is in
[kernel-7.3.7-rebase.md](kernel-7.3.7-rebase.md), and the one from 7.3.1
(the dropped 0003, tests) in [kernel-7.3.4-rebase.md](kernel-7.3.4-rebase.md).

| patch file | topic | document |
|---|---|---|
| `0001-KVM-arm64-Handle-Apple-PAuth-virtualization-state-under-VHE.patch` | KVM: Apple PAuth state for macOS guests | [kvm-apple-pauth.md](kvm-apple-pauth.md) (also [kvm-macos-guests.md](kvm-macos-guests.md), [kvm-pauth-provenance.md](kvm-pauth-provenance.md)) |
| `0002-KVM-arm64-emulate-MMIO-ldst-without-ISV.patch` | KVM: MMIO loads/stores without a syndrome | [kvm-mmio-without-isv.md](kvm-mmio-without-isv.md) |
| `0003-net-atlantic-AQC113-Enable-list-filters-relative-to-.patch` (**retired** in 7.3.4 `plus5`, #21: the 7.3.4 tree fixes it upstream) | atlantic: AQC113 list filters | [atlantic-aqc113-list-filters.md](atlantic-aqc113-list-filters.md) |
| `0004-drm-asahi-Drain-deferred-GPUVM-BOs-when-a-kernel-map.patch` (branch `kernel-7.2` only) | drm/asahi: kernel-VM BO leak | [asahi-gpu-kernel-vm-bo-drain.md](asahi-gpu-kernel-vm-bo-drain.md) |
| `0005-watchdog-apple-Optionally-start-the-watchdog-at-prob.patch` | apple_wdt: start the watchdog at probe (`apple_wdt.arm_at_boot=1`, off by default) | [apple-watchdog-arm-at-boot.md](apple-watchdog-arm-at-boot.md) |
| `0010-dt-bindings-pci-Add-Apple-T600x-tunnelled-PCIe-contr.patch` | tunnelled PCIe (APCIEC): binding | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0011-PCI-apple-Add-driver-for-the-T600x-tunnelled-PCIe-co.patch` | APCIEC: driver | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0012-arm64-dts-apple-t600x-Add-tunnelled-PCIe-controllers.patch` | APCIEC: SoC nodes | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0013-arm64-dts-apple-t600x-Enable-tunnelled-PCIe-on-j314-.patch` | APCIEC: board nodes | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0014-arm64-dts-apple-t8103-Add-tunnelled-PCIe-controllers.patch` | APCIEC: T8103 (M1) SoC nodes | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0015-arm64-dts-apple-t8103-j274-Enable-tunnelled-PCIe.patch` | APCIEC: M1 Mac mini board nodes | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `0020-thunderbolt-apple-Enable-E2E-flow-control-on-Tx-ring.patch` | thunderbolt-net: Tx E2E flag | [thunderbolt-net.md](thunderbolt-net.md) |
| `0021-net-thunderbolt-Enable-E2E-flow-control-on-the-Tx-ri.patch` | thunderbolt-net: Tx E2E | [thunderbolt-net.md](thunderbolt-net.md) |
| `0022-arm64-dts-apple-t600x-Mark-the-USB4-NHIs-as-DMA-cohe.patch` | thunderbolt-net: coherent NHIs | [thunderbolt-net.md](thunderbolt-net.md) |
| `0023-net-thunderbolt-Fix-a-lost-Tx-queue-wakeup.patch` | thunderbolt-net: lost wakeup | [thunderbolt-net.md](thunderbolt-net.md) |
| `0024-net-thunderbolt-Use-a-page-pool-for-Rx-buffers.patch` | thunderbolt-net: Rx page pool | [thunderbolt-net.md](thunderbolt-net.md) |
| `0025-thunderbolt-apple-Derive-a-per-machine-host-router-U.patch` | thunderbolt: per-machine UID | [thunderbolt-net.md](thunderbolt-net.md) |
| `0026-net-thunderbolt-Make-oversized-TSO-packets-forwardab.patch` | thunderbolt-net: forwarding TSO packets | [thunderbolt-net-tso-forwarding.md](thunderbolt-net-tso-forwarding.md) |
| `0027-net-thunderbolt-Segment-TSO-packets-the-receiver-wou.patch` | thunderbolt-net: TSO with a lowered MSS | [thunderbolt-net-tso-forwarding.md](thunderbolt-net-tso-forwarding.md) |
| `0030-pmdomain-apple-pmp-report-Use-a-64-bit-shift-for-the.patch` | PMP: 64-bit report bit | [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md) |
| `0031-pmdomain-apple-pmp-report-Add-a-DVFS-request-interfa.patch` | PMP: DVFS request interface | [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md) |
| `0032-interconnect-Export-icc_get.patch` | interconnect: export `icc_get()` | [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md) |
| `0033-interconnect-apple-Add-a-PMP-provider-for-fabric-and.patch` | PMP: interconnect provider | [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md) |
| `0034-soc-apple-Add-CPU-cluster-memory-bandwidth-votes.patch` | PMP: CPU cluster bandwidth votes | [pmp-fabric-dram-requests.md](pmp-fabric-dram-requests.md) |
| `0035-dt-bindings-power-apple-Add-the-PMP-power-state-repo.patch` | PMP: report-node binding | [pmp-gpu-report.md](pmp-gpu-report.md) |
| `0036-pmdomain-apple-pmp-report-Report-a-block-only-while-.patch` | PMP: report a block while its driver is bound | [pmp-gpu-report.md](pmp-gpu-report.md) |
| `0037-arm64-dts-apple-t600x-Report-the-GPU-to-the-PMP-whil.patch` | PMP: report the GPU (t6000/t6001) | [pmp-gpu-report.md](pmp-gpu-report.md) |
| `0040-btrfs-fix-the-fsverity-callback-where-unexpected-ran.patch` (**retired** in 7.3.7 `plus1`: Fedora's 7.3.7 patch has the fix) | btrfs: fs-verity verifies only the range read (mainline backport) | [btrfs-fsverity-partial-folio.md](btrfs-fsverity-partial-folio.md) |
| `0041-cpuidle-apple-Make-the-power-down-state-s-timing-tun.patch` | cpuidle-apple: power-down residency and exit latency as parameters | [cpuidle-apple-pd-residency.md](cpuidle-apple-pd-residency.md) (A/B: [cpu-power-ab.md](cpu-power-ab.md)) |
| `0042-cpufreq-Lower-cpuinfo.max_freq-again-when-software-b.patch` | cpufreq: boost=0 after boost=1 restores the non-boost limit | [cpufreq-boost-limits.md](cpufreq-boost-limits.md) |
| `0043-arch_topology-Include-boost-frequencies-in-the-capac.patch` | arch_topology: boost frequencies in the capacity reference (schedutil can use boost) | [cpufreq-boost-limits.md](cpufreq-boost-limits.md) |
| `0045-pmdomain-apple-pmp-report-Add-t8112-s-DVFS-request-s.patch` | PMP: t8112's request slots | [pmp-t6002-t8112.md](pmp-t6002-t8112.md) |
| `0046-interconnect-apple-pmp-icc-Check-the-agents-slots-ag.patch` | PMP: check the slot tables against the ADT | [pmp-t6002-t8112.md](pmp-t6002-t8112.md) |
| `0047-soc-apple-cpu-memvote-Handle-up-to-six-CPU-clusters.patch` | PMP: CPU votes for six clusters | [pmp-t6002-t8112.md](pmp-t6002-t8112.md) |
| `0048-interconnect-apple-pmp-icc-Add-t6002-and-t8112-s-slo.patch` | PMP: provider on t6002, t8112's slots | [pmp-t6002-t8112.md](pmp-t6002-t8112.md) |
| `0049-arm64-dts-apple-t6002-Report-the-GPU-to-the-PMP-whil.patch` | PMP: report the GPU (t6002) | [pmp-t6002-t8112.md](pmp-t6002-t8112.md) |
| `0050-sched-Export-the-sched_switch-tracepoint-to-modules.patch` | sched: export `sched_switch` (core hook) | [pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md) |
| `0051-sched-Add-per-task-memory-demand-state-for-bandwidth.patch` | sched: `task_struct::mem_demand` (core hook) | [pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md) |
| `0052-perf-core-Export-perf_event_read_local.patch` | perf: export `perf_event_read_local()` (core hook) | [pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md) |
| `0053-PM-EM-Export-the-runtime-table-helpers.patch` | EM: export the runtime table helpers (core hook) | [pmp-memdemand-core-hooks.md](pmp-memdemand-core-hooks.md) |
| `0054-soc-apple-cpu-memvote-Add-an-event-driven-engine-and.patch` | PMP: vote engine, `mode=cpufreq` | [pmp-memdemand.md](pmp-memdemand.md) |
| `0055-soc-apple-cpu-memvote-Add-mode-task-following-each-t.patch` | PMP: `mode=task`, per-task demand | [pmp-memdemand.md](pmp-memdemand.md) |
| `0056-soc-apple-cpu-memvote-Let-user-space-mark-tasks-and-.patch` | PMP: user-space hints (`hint=1`) | [pmp-memdemand-hints.md](pmp-memdemand-hints.md) |
| `0057-soc-apple-cpu-memvote-Add-the-requests-fabric-DRAM-p.patch` | PMP: fabric/DRAM power in the energy model (`em=1`) | [pmp-memdemand-energy-model.md](pmp-memdemand-energy-model.md) |
| `0058-soc-apple-cpu-memvote-Use-the-measured-PMP-timing-le.patch` | PMP: measured timing, E-cluster handling and power defaults | [pmp-memdemand.md](pmp-memdemand.md#measured-pmp-behaviour-0058) |
| `0059-soc-apple-cpu-memvote-Judge-short-bursts-and-memory-.patch` | PMP: `mode=auto` also sees memory latency (pointer chasing) and short bursts | [pmp-memvote-bursts-latency.md](pmp-memvote-bursts-latency.md) |
| `0060-rust-drm-Let-drivers-print-client-usage-statistics-i.patch` | Rust DRM: driver hook for fdinfo usage keys | [asahi-gpu-fdinfo.md](asahi-gpu-fdinfo.md) |
| `0061-rust-drm-gem-shmem-Report-residency-to-fdinfo-memory.patch` | Rust DRM shmem: `drm-resident-memory` | [asahi-gpu-fdinfo.md](asahi-gpu-fdinfo.md) |
| `0062-drm-asahi-Report-per-client-engine-time-and-memory-i.patch` | asahi: per-client engine time and memory in fdinfo | [asahi-gpu-fdinfo.md](asahi-gpu-fdinfo.md) |
| `0070`–`0074` | H13 resources, J314c stream assignments, explicit-load DART provider and scoped sleep callbacks; the J314c performance-level resources (0074, needs apple-ane 0.5.14.5 or later) | [apple-ane.md](apple-ane.md), [DT sources](ane-device-tree.md) |
| `0080-arm64-dts-apple-t600x-Fix-the-MSR-interrupt-numbers.patch` | t600x device trees: the MSR scaler's interrupts (off by 100) | [apple-msr.md](apple-msr.md) |
| `0081-arm64-dts-apple-t600x-t602x-Keep-die-1-s-MSRs-off-th.patch` | t6002/t6022 device trees: `APPLE_USE_PMP` builds (no effect without the flag) | [pmp-t6002-t8112.md](pmp-t6002-t8112.md#the-flag-build-and-pmp-dtb-0081) |
| `0082-arm64-dts-apple-t600x-The-MSR-DARTs-are-of-the-t8110.patch` | t600x device trees: the MSR scaler's DART type (no job completed) | [apple-msr.md](apple-msr.md#t600x-m1-promax) |
| `0090`-`0094` | fixes from 7.3.9: tls, signal, list_lru, MGLRU, af_key | [backports-7.3.9.md](backports-7.3.9.md) |
| `0100-arm64-apple-Opt-in-AMX-context-for-user-tasks-t6001-.patch` | arm64: Apple AMX for user tasks, saved and cleared at every switch (`apple_amx=on` with `kvm-arm.mode=none`, M1 Max only, off by default) | [apple-amx-context.md](apple-amx-context.md) |

Kernel configuration choices (`packages/kernel/configs/plus-aarch64.config`)
are explained in [packages/kernel/README.md](../packages/kernel/README.md#configs)
and in the document of the patch that needs them. Choices without a patch:
zram access times and block state, zstd as zswap's default
([zram-zswap-config.md](zram-zswap-config.md)).

### Other packages

| package | files | document |
|---|---|---|
| `apple-silicon-thunderbolt` | `60-apciec-nvme-apst.rules` | [thunderbolt-pcie-apciec.md](thunderbolt-pcie-apciec.md) |
| `apple-silicon-thunderbolt` | `61-thunderbolt-net-threaded.rules` | [thunderbolt-net.md](thunderbolt-net.md) |
| `dkms-apple-avd` | `packages/apple-avd/patches/0001-0005` | [apple-avd-fixes.md](apple-avd-fixes.md) |
| `apple-ave`, `dkms-apple-ave` | vendored driver and overlays, firmware tool, the PMP interconnect vote | [apple-ave.md](apple-ave.md) |
| `apple-ane` | explicit-load T6001 ANE DKMS package; per-client usage in DRM fdinfo (0.5.14.7); completion wait without the 1 µs poll (0.5.14.9, opt-in) | [apple-ane.md](apple-ane.md) ([completion wait](apple-ane.md#completion-wait-05149), [decision](decisions/261218-190000-01-ane-completion-wait.md); [fdinfo](apple-ane.md#per-client-usage-fdinfo-05147), [decision](decisions/261209-122000-01-ane-fdinfo.md)), [lab measurements](apple-ane-lab.md), [measurements and charts](apple-ane-performance.md) (drawn by `scripts/apple-ane-charts.py` from [data/apple-ane/](data/apple-ane/)) |
| `mesa-honeykrisp-plus` | a pinned Mesa branch, `honeykrisp-plus` (no patch files): 16-bit varyings (were patches 0001-0002) | [honeykrisp-16bit-varyings.md](honeykrisp-16bit-varyings.md) |
| `mesa-honeykrisp-plus` | `honeykrisp-plus`: dma-buf import failure instead of abort | [honeykrisp-dma-buf-import-failure.md](honeykrisp-dma-buf-import-failure.md) |
| `mesa-honeykrisp-plus` | `honeykrisp-plus`: colour rasterization-order attachment access | [honeykrisp-ordered-attachment-access.md](honeykrisp-ordered-attachment-access.md) |
| `mesa-coopmat` | a pinned Mesa branch (no patch files) | [mesa-coopmat.md](mesa-coopmat.md) |
| `qemu-vmapple` | a pinned QEMU fork (no patch files) | [packages/qemu-vmapple/README.md](../packages/qemu-vmapple/README.md); KVM side: [kvm-macos-guests.md](kvm-macos-guests.md) |
| `apple-pmp-enable` | `pmp-dtb` (the `APPLE_USE_PMP` device tree fixup), `apple-pmp-enable` (the trial boot), `validated.txt` | [pmp-enable.md](pmp-enable.md) |
| `reims-vgpu-backend` | a pinned Reims fork (no patch files) | [packages/reims-vgpu-backend/README.md](../packages/reims-vgpu-backend/README.md) |

`mesa-honeykrisp-plus`'s branch also carries the `coopmat-27` series
([mesa-coopmat.md](mesa-coopmat.md)), including fragment shader interlock,
and OpenCL/BO-cache commits listed in
[its README](../packages/mesa-honeykrisp-plus/README.md#what-it-carries).
`qemu-vmapple` and `reims-vgpu-backend` build forks whose changes are
documented in those repositories; this repository carries only their
packaging, explained in the package READMEs and in LICENSING.md.

## Other documents

| document | what |
|---|---|
| [kvm-macos-guests.md](kvm-macos-guests.md) | using the KVM patches for macOS guests: switches and checks |
| [kvm-pauth-provenance.md](kvm-pauth-provenance.md) | how kernel patch 0001 was written (clean-room process, sources, incidents, tests) |
| [kernel-7.3.8-rebase.md](kernel-7.3.8-rebase.md) | the move from 7.3.7 `plus5` to 7.3.8 (`plus1` to `plus3`): pins, the two Asahi fixups, release ordering, patches, DKMS packages, checks, a hardware test on an M1 Max |
| [kernel-7.3.7-rebase.md](kernel-7.3.7-rebase.md) | the move from 7.3.4 `plus9` to 7.3.7 `plus1`: pins, release ordering, the dropped 0040, the new config symbol, DKMS packages, compile checks (not booted yet) |
| [kernel-7.3.4-rebase.md](kernel-7.3.4-rebase.md) | the move from 7.3.1 `plus4` to 7.3.4 `plus5`: pins, release ordering, patch and config changes, tests (M1 Max and M1 Pro) |
| [cpu-power-ab.md](cpu-power-ab.md) | the CPU idle and frequency power switches (0041-0043 and config) and how to A/B them: parameters, what to measure, baseline idle statistics, results on an M1 Max |
| [benchmarks.md](benchmarks.md) | measured results of the patches and packages, as charts and tables, each citing the document it comes from; charts drawn by `scripts/bench-charts.py` from [data/benchmarks.json](data/benchmarks.json) into `img/` |
| [kernel-release-naming.md](kernel-release-naming.md) | the kernel's version-release scheme, its history and how it sorts against `@asahi`'s kernels |
| [consolidation-plan.md](consolidation-plan.md) | inventory of kernel-side work and what is carried, decided 2026-11-17 |
| [maintainer-guide.md](maintainer-guide.md) | building, rebasing and bumping the packages |
| [release-process.md](release-process.md) | versions and releases |
| [update-policy.md](update-policy.md) | how each package follows its upstream |
