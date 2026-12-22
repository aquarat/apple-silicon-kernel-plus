# apple-silicon-kernel-plus

RPM packages for Fedora Asahi Remix on Apple silicon Macs, built and
hosted in the COPR
[`aquarat/apple-silicon-kernel-plus`](https://copr.fedorainfracloud.org/coprs/aquarat/apple-silicon-kernel-plus/)
(Fedora 44, aarch64):

- **a kernel** from the Asahi Linux tree (Linux 7.3.8), packaged like
  Fedora's `kernel-16k`, with Thunderbolt/USB4 host support, NVMe in
  Thunderbolt enclosures, fast Thunderbolt networking between Macs, KVM
  support for macOS guests, and power-management (PMP) patches that give
  M1 Pro/Max their full memory bandwidth with the PMP's power saving;
- **video drivers**: the AVD decoder with fixes for long-running streams,
  and an AVE hardware encoder driver (H.264/HEVC);
- **userspace**: patched Vulkan drivers, and QEMU for macOS guests with
  their paravirtual GPU as a separate program.

**Unofficial.** This project is not affiliated with or endorsed by Asahi
Linux, Fedora or Apple. Do not report bugs from these packages to Asahi
Linux or Fedora; report them here.

## Packages

| package | what | status | in COPR |
|---|---|---|---|
| `kernel` (`kernel-16k-*`) | Linux 7.3.8 from the Asahi tree with this project's patches ([below](#the-kernel)). [packages/kernel](packages/kernel) | **experimental** ([why](packages/kernel/README.md)) | yes, `7.3.7-900.asahiwip.plus5` |
| `apple-silicon-thunderbolt` | udev rules: NVMe power-state transitions (APST) off for drives in Thunderbolt enclosures (they drop the USB4 link otherwise), threaded NAPI with GRO off for Thunderbolt networking. [packages/apple-silicon-thunderbolt](packages/apple-silicon-thunderbolt) | experimental | yes, `1.1-1` |
| `dkms-apple-avd` | The Asahi AVD video decoder driver with fixes for long-running streams, built by DKMS. [packages/apple-avd](packages/apple-avd) | stable | yes, `7.3.1.2-1` |
| `apple-ave`, `dkms-apple-ave` | A V4L2 H.264/HEVC encoder driver for the AVE block, reverse engineered, and `apple-ave-fetch-firmware`, which makes its firmware files on your Mac from Apple's own image. No Apple firmware or Apple data included. [packages/apple-ave](packages/apple-ave) | **experimental** ([why](packages/apple-ave/README.md#status)) | yes, `0.99.6-3` |
| `dkms-apple-msr` | The Asahi MSR scaler and colour-space converter driver (V4L2 mem2mem) with fixes and real scaling filters, and `msr-overlay`, which adds the MSR node to a running device tree that has none. [packages/apple-msr](packages/apple-msr), [docs/apple-msr.md](docs/apple-msr.md) | **works on M2 (t8112); opt-in on M1 Max (one tested); M1 Pro/Ultra untested** ([status](docs/apple-msr.md#status-works-on-m2-t8112-opt-in-on-m1-max-t6001)) | no |
| `apple-ane` | Explicit-load H13 Neural Engine DKMS sources for the 14-inch M1 Max MacBook Pro. [Installation and qualification](docs/apple-ane.md) | Packaged inference verified on J314c; actual system sleep untested | no |
| `mesa-honeykrisp-plus` | Mesa's Asahi Vulkan driver (Honeykrisp) for macOS guests' GPU, from the `honeykrisp-plus` branch (the default) of [aquarat/mesa](https://github.com/aquarat/mesa): shader compiler fixes for Metal shaders, fragment shader interlock and rasterization-order attachment access, plus the compute series of `mesa-coopmat`. Installed beside the system Mesa and used only through `VK_DRIVER_FILES` ([macOS guest GPU](#the-macos-guest-gpu)). [packages/mesa-honeykrisp-plus](packages/mesa-honeykrisp-plus) | experimental (Mesa 27.0.0-devel branch since 2026-12-01) | yes, `27.0.0~devel^20261201git574163f-1` |
| `mesa-coopmat` | Mesa's Asahi Vulkan driver from the `honeykrisp-plus` branch of [aquarat/mesa](https://github.com/aquarat/mesa) (Mesa main + `VK_KHR_cooperative_matrix`; the same source as `mesa-honeykrisp-plus`), pinned to one commit, for GPU compute through ggml (llama.cpp, stable-diffusion.cpp). Its own versioned directory, opt-in per process with `with-coopmat <command>`; the system Mesa stays the default. [packages/mesa-coopmat](packages/mesa-coopmat) | experimental (new package) | yes, `27.0.0~devel^20261201git574163f-1` |
| `qemu-vmapple` | QEMU with the `vmapple` machine for macOS guests, installed beside Fedora's qemu. Its paravirtual GPU runs out of process (`apv-gpu-proxy` forwards it to `reims-vgpu-backend`). [packages/qemu-vmapple](packages/qemu-vmapple) | experimental (in production use since 2026-10-19) | yes, `11.1.50^20261110gitacde6ba-2` |
| `reims-vgpu-backend` | Reims, the paravirtual GPU of macOS guests, as its own program: runs the guest's Metal work on the host's Vulkan driver (with `mesa-honeykrisp-plus`), for `qemu-vmapple` ([macOS guest GPU](#the-macos-guest-gpu)). [packages/reims-vgpu-backend](packages/reims-vgpu-backend) | experimental (in production use since 2026-10-19) | yes, `0.1.0^20261201git036bd97-2` |
| `apple-pmp-enable` | Opt-in: turns the PMP on for the validated M1 Pro/Max laptops by patching your board's device tree into m1n1's stage 2, through a self-reverting trial boot with a dead-man timer; refuses unvalidated boards and trees; installing it changes nothing. [packages/apple-pmp-enable](packages/apple-pmp-enable), [docs/pmp-enable.md](docs/pmp-enable.md) | **experimental** (new package) | yes, `1.0-1` |
| `astop` | A terminal dashboard (like mactop) for CPU clusters and frequencies, GPU and Neural Engine use per process, power, sensors and memory, built from [aquarat/apple-silicon-kernel-plus-utilities](https://github.com/aquarat/apple-silicon-kernel-plus-utilities). Python 3, no other dependencies. To take only astop from this COPR, add `includepkgs=astop` to the repo file ([how](https://github.com/aquarat/apple-silicon-kernel-plus-utilities#install)) | new | yes, `0.3.0-1` |

"In COPR" is the newest successful build for `fedora-44-aarch64` when this
README was last updated; the
[COPR's package list](https://copr.fedorainfracloud.org/coprs/aquarat/apple-silicon-kernel-plus/packages/)
is always current. (`qemu-vmapple-kvm-nisv` is retired: an empty package
now, see [its README](packages/qemu-vmapple/README.md#qemu-vmapple-kvm-nisv-retired).)

## Install

```sh
sudo dnf copr enable aquarat/apple-silicon-kernel-plus
sudo dnf upgrade                      # moves you to this project's kernel (see below)
sudo dnf install dkms-apple-avd       # and/or: apple-ave, mesa-honeykrisp-plus, mesa-coopmat,
                                      #   apple-silicon-thunderbolt, qemu-vmapple (recommends reims-vgpu-backend)
```

DKMS packages need `kernel-16k-devel` for each installed kernel.

**Enabling this COPR moves you to this project's kernel, and that kernel is
experimental.** It is built from the Asahi Linux kernel tree, usually newer
than the one `@asahi` ships, and sorts as newer than every `@asahi` kernel
of the same or an older Linux version, so `dnf upgrade` installs it and
makes it the default boot entry. Read [Rollback](#rollback) before you do:
going back to a stock kernel of an older Linux version needs one extra
step.

## The kernel

`7.3.8-900.asahiwip.plus4`: Fedora's `kernel-16k` packages (Fedora's
`kernel.spec` and configuration with `@asahi`'s configuration on top),
built from the Asahi Linux tree's `asahi-wip` branch at `8e06d4a23bae`
(Linux 7.3.8), plus:

| area | patches | what | document |
|---|---|---|---|
| Thunderbolt/USB4 | (Asahi tree) | the host driver, built as modules; USB3 tunnels and XDomain; no DisplayPort tunnels | [packages/kernel](packages/kernel/README.md#thunderbolt-in-this-kernel) |
| NVMe in Thunderbolt enclosures | 0010-0015 | `pcie-apple-apciec`: PCIe tunnels on M1 Pro/Max/Ultra and the M1 Mac mini | [thunderbolt-pcie-apciec.md](docs/thunderbolt-pcie-apciec.md) |
| Thunderbolt networking | 0020-0027 | flow control, coherent DMA, a lost wakeup, an Rx page pool, per-machine UIDs, forwarding TSO packets across a bridge, TSO with a lowered MSS: about 3 to 21 Gb/s | [thunderbolt-net.md](docs/thunderbolt-net.md), [thunderbolt-net-tso-forwarding.md](docs/thunderbolt-net-tso-forwarding.md) |
| boot watchdog (opt-in) | 0005 | `apple_wdt.arm_at_boot=1` starts the hardware watchdog when the driver loads; the kernel feeds it until user space takes it over, so a hang resets the machine within 30 s (off by default) | [apple-watchdog-arm-at-boot.md](docs/apple-watchdog-arm-at-boot.md) |
| GPU use per process | 0060-0062 | `asahi` reports each client's vertex, fragment and compute time (ns) and its GPU memory in `/proc/<pid>/fdinfo`, the standard DRM usage keys GPU monitors read; `asahi.engine_stats=0` turns the timing off | [asahi-gpu-fdinfo.md](docs/asahi-gpu-fdinfo.md) |
| macOS guests (KVM) | 0001-0002 | Apple PAuth state for guests; MMIO loads/stores without a syndrome (both on) | [kvm-macos-guests.md](docs/kvm-macos-guests.md) |
| power management (PMP) | 0030-0037, 0045-0059 | fabric/DRAM bandwidth requests and the GPU's power-state report ([below](#power-management-pmp)); M1 Ultra and M2 (untested); more request policies (tested on M1 Max; task experimental); the default policy also serves memory latency and short bursts | [pmp-fabric-dram-requests.md](docs/pmp-fabric-dram-requests.md), [pmp-gpu-report.md](docs/pmp-gpu-report.md), [pmp-t6002-t8112.md](docs/pmp-t6002-t8112.md), [pmp-memdemand.md](docs/pmp-memdemand.md), [pmp-memvote-bursts-latency.md](docs/pmp-memvote-bursts-latency.md) |
| CPU idle and frequency | 0041-0043 | the power-down idle state's residency and exit latency as parameters, residency default 1 ms instead of 10 ms (0.13 W less at idle on an M1 Max, 3.4 W less with a 5 ms timer on every CPU); `boost=0` after `boost=1` restores the non-boost limit; schedutil can use the boost frequencies when boost is on (off by default) | [cpu-power-ab.md](docs/cpu-power-ab.md), [cpuidle-apple-pd-residency.md](docs/cpuidle-apple-pd-residency.md), [cpufreq-boost-limits.md](docs/cpufreq-boost-limits.md) |
| Apple AMX (opt-in, experimental) | 0100 | user programs can run AMX matrix instructions; the kernel saves and clears the context at every switch, so a core never powers down with a live context (that crashes the machine). `apple_amx=on`, M1 and M1 Max only, off by default; signal frames, ptrace, core dumps and KVM guests handled | [apple-amx-context.md](docs/apple-amx-context.md) |
| fixes from 7.3.9 | 0090-0094 | kernel TLS writing into other files' page cache, a lockup in `kill()`, two crashes when cgroups are removed, an `af_key` use after free | [backports-7.3.9.md](docs/backports-7.3.9.md) |
| config | | `CONFIG_VIDEO_APPLE_MSR=m` (Apple's MSR scaler, new in the 7.3.4 tree), `CONFIG_HID_APPLE_ACTUATOR=m` (trackpad haptics, new in the 7.3.7 tree), the TEO cpuidle governor and lazy RCU built in but off by default (for A/B tests), and the options the patches need | [packages/kernel](packages/kernel/README.md#configs) |
| compressed swap (config) | | zram page access times (`idle <seconds>`) and `block_state`; zswap defaults to zstd (1.36-1.6x denser than lzo on 16K heap pages) | [zram-zswap-config.md](docs/zram-zswap-config.md) |

The AQC113 10GbE fix of earlier releases (0003) is no longer carried: the
7.3.4 tree fixes it itself. Nor is the btrfs fs-verity backport of 7.3.4
`plus7` to `plus9` (0040, mainline `254e15591ee4`): Fedora's 7.3.7 patch
has it ([btrfs-fsverity-partial-folio.md](docs/btrfs-fsverity-partial-folio.md)).
Every patch has a document in [docs/](docs/README.md); the 7.3.1 to 7.3.4
move is in [kernel-7.3.4-rebase.md](docs/kernel-7.3.4-rebase.md), the
7.3.4 to 7.3.7 move in [kernel-7.3.7-rebase.md](docs/kernel-7.3.7-rebase.md),
the 7.3.7 to 7.3.8 move in [kernel-7.3.8-rebase.md](docs/kernel-7.3.8-rebase.md).

## Power management (PMP)

The power management coprocessor (PMP) of the M1 Pro and M1 Max sets the
SoC, fabric and DRAM-controller performance states. Asahi's `pmp` driver
can start it, and running it saves about 1.3 W on an M1 Max laptop, idle
or busy. But nothing in Linux asked it for bandwidth, so with the PMP
running, CPU memory bandwidth halved and the GPU lost 3-20 % on
memory-bound work. Patches 0030-0037 fix both:

- **0030-0034, CPU and encoder bandwidth requests.** `pmp-report` gains a
  request interface to the PMP's dashboard (0030, 0031); an interconnect
  provider, `apple-pmp-icc`, turns bandwidth into fabric/DRAM levels per
  agent (0032, 0033); and `apple-cpu-memvote` asks for bandwidth for a CPU
  cluster while it misses its L1 cache often (0034; `mode=auto|off|force`).
  `apple-ave` votes for the encoder through the same provider. 10-thread
  STREAM on an M1 Max: 55 GB/s with the PMP running and no requests,
  about 160 with them (110 with the PMP not running), with no measurable
  cost at idle or under compute-bound load.
- **0035-0037, the GPU's report.** The PMP raises fabric and DRAM for the
  GPU only when the GPU is reported powered on, and Asahi's t600x device
  trees had no report entry for it. 0037 adds one (`report@9`), which
  0036 sets while the GPU driver is bound (setting it before the GPU
  firmware boots hung an M1 Max); 0035 is its binding. GPU mat-vec bf16
  on an M1 Max: 191 to 263 GB/s (237 with the PMP not running).
- **0050-0058, more request policies.** `apple-cpu-memvote` can also
  decide with the CPU frequency every ~1 ms (`mode=cpufreq`: works, not
  better than the default), follow each task's own memory intensity across
  clusters (`mode=task`: experimental, ~3 % per context switch), take
  hints from user space for processes and cgroups (`hint=1`), and add the
  requests' fabric/DRAM power to the energy model (`em=1`: no measurable
  effect); all switchable at run time, off by default. The default
  `mode=auto` now drops the E cluster's request after 10 ms instead of
  100, which cut its request time by three quarters at the same bandwidth
  ([pmp-memdemand.md](docs/pmp-memdemand.md); test kit
  [tests/pmp-memdemand](tests/pmp-memdemand/README.md)).
- **0059, latency and bursts.** With the PMP running, a dependent chain
  of DRAM loads (pointer chasing) misses the cache too rarely for the
  bandwidth rule and ran at the lowest fabric/DRAM state: 202 ns per load
  on an M1 Max, against 116 with the PMP not running. `mode=auto` now also
  asks for CPUs that miss and retire few instructions (106 ns, ~20 % less
  energy per load), and judges CPUs that ran a short burst (5 ms bursts
  20 to 22 GB/s, a thread hopping between clusters 55 to 64 GB/s), with
  no cost at idle or under compute-bound load
  ([pmp-memvote-bursts-latency.md](docs/pmp-memvote-bursts-latency.md)).

| SoC | machines | status |
|---|---|---|
| t6000 M1 Pro | MacBook Pro 14"/16" | validated on a 14" (CPU requests, GPU report, encoder vote) |
| t6001 M1 Max | MacBook Pro 14"/16", Mac Studio | validated on a 14" MacBook Pro; not yet run with the PMP on a Mac Studio |
| t6002 M1 Ultra | Mac Studio | kernel side added, untested (0045-0049: CPU requests for both dies' clusters, GPU report); the PMP has never been run on a two-die machine; its device tree fixup passes the checks (0081), but `apple-pmp-enable` refuses the board ([pmp-t6002-t8112.md](docs/pmp-t6002-t8112.md)) |
| t8112 M2 | | not supported: request slots known, request levels not (no provider); in a test its PMP firmware crashed unless the neural engine stayed powered (the 7.3.4 tree now keeps it powered while the PMP runs), and the encoder was slower with the PMP |
| t8103 M1, M2 Pro/Max/Ultra and later | | not covered (t8103 has an older PMP without Asahi support) |

**What it takes to turn on.** On a machine without the PMP running, these
patches do nothing (nothing is written, nothing is sampled), and that is
the default: the PMP runs only when m1n1's stage 2 (`m1n1/boot.bin` on the
EFI partition) carries device trees built with `APPLE_USE_PMP`. m1n1 then
copies the PMP's tunables from Apple's device tree and enables the node.
Fedora's device trees are built without it, and `update-m1n1` writes them
as they are. So activation means rebuilding the stage 2 with PMP-enabled
device trees for your board, which changes your boot path: a bad image is
recovered from macOS recovery (copy the previous `boot.bin` back).
[`apple-pmp-enable`](docs/pmp-enable.md) does that step, opt-in, for the
validated laptops (14" M1 Pro and M1 Max on the 7.3.4 `plus5` kernel): it
patches only your board's device tree, refuses any tree it was not
validated on, and tries the result as a self-reverting one-shot boot that
it keeps only after its boot checks pass. Read
[its document](docs/pmp-enable.md) first, including the recovery steps.

## Benchmarks

Measured on real machines and taken from the documents in `docs/`; all
charts, tables and their sources: [docs/benchmarks.md](docs/benchmarks.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/pmp-cpu-stream-dark.svg">
  <img alt="CPU STREAM bandwidth on an M1 Max with 10 threads: copy 110 GB/s with the PMP not running, 54.5 with the PMP running and no requests, 160.6 with apple-cpu-memvote; triad 133, 67.2 and 165.5" src="docs/img/pmp-cpu-stream.svg" width="760">
</picture>

CPU memory bandwidth on an M1 Max: the PMP alone halves it, the CPU
requests (0030-0034) more than restore it
([pmp-fabric-dram-requests.md](docs/pmp-fabric-dram-requests.md)).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/pmp-gpu-matvec-dark.svg">
  <img alt="GPU mat-vec bandwidth on an M1 Max: f32 167.6, 162.7, 171.8 GB/s; f16 217.4, 190.8, 221.8; bf16 236.9, 190.7, 263.1; q4_0 147.8, 134.4, 154.4, for PMP not running, PMP running without the GPU report, and with it" src="docs/img/pmp-gpu-matvec.svg" width="760">
</picture>

GPU memory bandwidth on an M1 Max with the GPU report (0035-0037)
([pmp-gpu-report.md](docs/pmp-gpu-report.md),
[kernel-7.3.4-rebase.md](docs/kernel-7.3.4-rebase.md)). On an M1 Pro the
two fixes together took the GPU from about 42 to 82-125 GB/s and 8-thread
STREAM from about 34 to 141-144 GB/s
([chart](docs/benchmarks.md#m1-pro-both-fixes-together)).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/tbnet-loopback-dark.svg">
  <img alt="Thunderbolt networking loopback on an M1 Max Mac Studio, one direction: unpatched 3.4 Gb/s, with dma-coherent NHIs 4.0-4.2, with Tx E2E 4.8, with ring 1024 and threaded NAPI 8.2, with 0020-0024 and the udev rule 21.2" src="docs/img/tbnet-loopback.svg" width="760">
</picture>

Thunderbolt networking, patch by patch, over a 20 Gb/s x2 link
([thunderbolt-net.md](docs/thunderbolt-net.md)); Mac to Mac 21.4 Gb/s
single stream, and forwarding through a bridging Mac 19.1-19.5 Gb/s
([thunderbolt-net-tso-forwarding.md](docs/thunderbolt-net-tso-forwarding.md)).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/ave-encode-dark.svg">
  <img alt="AVE 1080p H.264 encode, frames per second: M1 Pro about 64 without the PMP vote and 194 with it; M1 Max 70 and 170; M1 156 (no PMP); M2 158 (slower with the PMP, not used); M1 Ultra 57 per encoder (PMP not used)" src="docs/img/ave-encode.svg" width="760">
</picture>

The AVE hardware encoder, 1080p H.264, with and without the PMP vote
([packages/apple-ave](packages/apple-ave/README.md)). Also in
[benchmarks.md](docs/benchmarks.md): system power with the PMP, TSO
forwarding, and the AVD decoder's CPU time.

## Supported hardware

As the sources state; "tested" means on at least one machine of that SoC.

| package | SoCs |
|---|---|
| kernel | what the Asahi tree supports (M1 and M2 families). Thunderbolt/USB4: described by the Asahi device trees for t8103, t8112 and t600x; Thunderbolt networking tested Mac-to-Mac between t6001, t8103, t8112 and t6002, including a Mac bridging its 10GbE port and Thunderbolt ports for other Macs; PCIe tunnels on t600x and the t8103 Mac mini with `pcie-apple-apciec` (tested on t6001, Mac Studio port 3, NVMe enclosure, and on t8103 j274, port 1, a 10GbE adapter; known issues in [apple-silicon-thunderbolt-linux](https://github.com/aquarat/apple-silicon-thunderbolt-linux#status-and-known-issues)). The KVM PAuth patch acts only on M1 and M2 CPUs under VHE on bare metal; macOS guests tested on t6001 and t6002. PMP patches: t6000 and t6001; t6002 added but untested ([above](#power-management-pmp)) |
| dkms-apple-avd | M1 family (t8103, t6000, t6001, t6002); t8112: H.264 works, HEVC times out (open) |
| apple-ave | t6000, t8103 (H.264 without B frames), t8112; t6001 and t6002 after enabling them. All with the macOS 13.5 system firmware ([details](packages/apple-ave/README.md#supported-socs)) |
| mesa-honeykrisp-plus | M1 and M2 GPUs, as Mesa's Asahi driver |
| mesa-coopmat | M1 and M2 GPUs; run on t6001 (M1 Max) |
| qemu-vmapple | hosts that run the kernel above; macOS 13 and 26 guests used on t6001 and t6002 hosts |
| reims-vgpu-backend | M1 and M2 GPUs, with `mesa-honeykrisp-plus`; the out-of-process GPU used with macOS 26 guests on a t6002 host |
| apple-pmp-enable | 14" MacBook Pro with M1 Pro (t6000-j314s) or M1 Max (t6001-j314c), with this project's 7.3.4 `plus5` kernel; every other board and device tree is refused ([why](docs/pmp-enable.md#validated-boards)) |

## Kernel release naming

The kernel is `<Linux version>-<N>.asahiwip.plus<M>.fc44`, now
`7.3.8-900.asahiwip.plus4.fc44` (`uname -r`:
`7.3.8-900.asahiwip.plus4.fc44.aarch64+16k`). `N` starts at 900 for each
Linux version, above any release number `@asahi` uses (400 and up), so for
the same Linux version this project's kernel sorts first; `plus<M>` goes up
when only this project's patches, configs or packaging change. The history
and the `rpmdev-vercmp` checks are in
[docs/kernel-release-naming.md](docs/kernel-release-naming.md).

Once `@asahi` publishes a kernel of a newer Linux version than this
project's, `dnf upgrade` offers `@asahi`'s, which has none of this
project's changes. To stay on this project's kernels, give the COPR
repository a higher priority:

```sh
sudo dnf config-manager setopt "copr:copr.fedorainfracloud.org:aquarat:apple-silicon-kernel-plus.priority=10"
```

## Rollback

Kernels are install-only: the previous ones stay installed and are listed
in the boot menu. **But do not boot a kernel of an older Linux version
than this project's newest installed kernel without switching the device
trees first.** m1n1 gives the kernel the device trees in the EFI
partition's `m1n1/boot.bin`, and `update-m1n1` writes the device trees of
the newest installed kernel there. The Asahi device trees change between
Linux versions: a 7.1 kernel booted with 7.2 (or later) trees hung in
testing before the network came up (the likely cause: the display
controller's IOMMU cells changed in 7.2), and other older-kernel, newer-tree
pairs are untested. So point `/boot/dtb` (what `update-m1n1` reads) at the
older kernel's own trees before you boot it:

```sh
sudo dnf copr disable aquarat/apple-silicon-kernel-plus
sudo dnf remove dkms-apple-avd apple-ave dkms-apple-ave mesa-honeykrisp-plus mesa-coopmat 'qemu-vmapple*' reims-vgpu-backend   # what you installed
dnf list --installed 'kernel-16k-core'          # is a stock (.asahi.fc44) kernel installed?
dnf list --available --showduplicates 'kernel-16k'   # if not: the stock versions @asahi offers
sudo dnf install kernel-16k-<version>.asahi.fc44     # one of them, e.g. kernel-16k-7.2.12-402.asahi.fc44
K=<version>.asahi.fc44.aarch64+16k              # the stock kernel's release, as in /boot/vmlinuz-*
sudo ln -sfn "dtb-$K" /boot/dtb && sudo update-m1n1   # boot.bin now has that kernel's device trees
sudo grubby --set-default "/boot/vmlinuz-$K"
sudo reboot
# after booting the stock kernel:
sudo dnf remove $(rpm -qa 'kernel-16k*' | grep '\.asahiwip\.')
sudo dnf remove $(rpm -qa 'kernel-16k*' | grep '\.asahi\.plus[0-9]')   # older kernels of this project, if any
sudo dnf distro-sync
```

If an older kernel was booted with newer device trees and hangs: the
previous image is kept as `m1n1/boot.bin.old` on the EFI partition. In
macOS recovery (hold the power button, Options, Terminal), mount the EFI
partition of the Asahi install (`diskutil list`, `diskutil mount diskXsY`)
and copy `boot.bin.old` over `boot.bin`.

Keeping an older kernel's device trees on purpose: setting
`DTBS=/usr/lib/modules/<older kernel>/dtb` in `/etc/sysconfig/update-m1n1`
makes every kernel boot with those trees, so that kernel stays safe to
boot. Newer kernels may then miss nodes they need: this project's 7.2
kernel booted with 7.1-based trees in testing (on a headless machine), but
without Thunderbolt, which needs the 7.2 trees' nodes.

## Using the KVM patches (macOS guests)

**macOS licence.** These packages contain no macOS software: you install
macOS in a guest from your own copy. macOS guests remain subject to Apple's
macOS software licence agreement, whose virtualisation terms allow macOS
virtual machines only on Apple-branded hardware that is already running
the Apple Software (macOS). Running them on a Mac booted into Linux may
not meet those terms. You are responsible for complying with Apple's
licence; this project makes no claim that any particular use does.

Patch 0001 (PAuth VM-key context) is always active; it only affects guests
on Apple CPUs. Patch 0002 (emulation of MMIO loads/stores that fault without
an instruction syndrome, which macOS guests need because XNU accesses the
interrupt controller with such instructions) is **on by default** from the
7.2.11 kernel (it was off up to 7.1.13). Nothing needs installing or
setting; `qemu-vmapple-kvm-nisv` is retired.

Check: `cat /sys/module/kvm/parameters/emulate_nisv_ldst` prints `Y`.
On a stock kernel the file does not exist. To turn it off:
`kvm.emulate_nisv_ldst=0` on the kernel command line, or `echo N | sudo tee
/sys/module/kvm/parameters/emulate_nisv_ldst` until the next reboot. More
in [docs/kvm-macos-guests.md](docs/kvm-macos-guests.md).

## The macOS guest GPU

A macOS guest's GPU is Apple's paravirtual GPU, served on the host by three
packages that go together:

| package | role | source |
|---|---|---|
| `qemu-vmapple` | QEMU with the `vmapple` machine; its `apv-gpu-proxy` device forwards the GPU to a separate process | [aquarat/qemu-reims-vgpu](https://github.com/aquarat/qemu-reims-vgpu) |
| `reims-vgpu-backend` | Reims: decodes the guest's Metal command stream and runs it on Vulkan; metal2vulkan translates the guest's shaders (Metal AIR to SPIR-V) | [aquarat/reims-vgpu](https://github.com/aquarat/reims-vgpu) ([README.asahi.md](https://github.com/aquarat/reims-vgpu/blob/master/README.asahi.md): what renders, what is open), [aquarat/metal2vulkan](https://github.com/aquarat/metal2vulkan) (branch `asahi`) |
| `mesa-honeykrisp-plus` | the Vulkan driver Reims must run on | [aquarat/mesa](https://github.com/aquarat/mesa) (branch `honeykrisp-plus`, the default) |

Run the backend with this package's driver (`honeykrisp-plus
reims-vgpu-backend --socket ...`), not the system Mesa: stock Honeykrisp
aborts on 16-bit varyings in translated shaders, and lacks fragment shader
interlock (the macOS login window's compositor pass) and rasterization-order
attachment access (framebuffer fetch on multisampled targets). Without them
Reims refuses those passes by name and they are missing on screen.

With these, a macOS 26.4 guest draws a complete login window and an iOS
26.4 simulator home screen. The guest side (building and running macOS
guests, CI runners, the test harness) is
[aquarat/apple-macos-arm64-vm-guest](https://github.com/aquarat/apple-macos-arm64-vm-guest);
setting up a guest with these packages: [packages/qemu-vmapple](packages/qemu-vmapple/README.md)
and [docs/kvm-macos-guests.md](docs/kvm-macos-guests.md).

## Firmware for the AVE encoder

No Apple firmware, and no data taken from Apple's files, is in this
repository or its packages. `apple-ave-fetch-firmware` makes the files on
your Mac from your own copy of Apple's macOS 13.5 files (the kernelcache
the Asahi installer left on the EFI partition, plus a directory or a local
restore image), and checks each against known sha256 values. It reads only
local files unless you pass `--download-from-apple`, which reads the
missing parts of Apple's restore image from Apple's servers after a notice
that this is Apple software under Apple's licence terms:
[packages/apple-ave/apple-ave-firmware.md](packages/apple-ave/apple-ave-firmware.md).

## Update policy

Short version ([docs/update-policy.md](docs/update-policy.md)):

- **kernel:** a pinned commit of the Asahi tree,
  moved by hand after it has run on test machines. A daily job reports
  when `asahi-wip`, kernel.org's stable series or `@asahi` move, and starts
  the COPR build after a bump is merged. Stable and security fixes arrive
  only with such a bump.
- **dkms-apple-avd:** rebased when this project's kernel moves to a new
  kernel series; until then DKMS skips the new series and the in-tree
  driver is used.
- **mesa-honeykrisp-plus:** follows the `honeykrisp-plus` branch of aquarat/mesa, by hand, after testing with macOS guests (see [docs/update-policy.md](docs/update-policy.md)).
- **mesa-coopmat:** follows the `honeykrisp-plus` branch of aquarat/mesa (like mesa-honeykrisp-plus), by hand (see [docs/mesa-coopmat.md](docs/mesa-coopmat.md)).
- **qemu-vmapple, reims-vgpu-backend, apple-ave:** follow their upstream
  repositories, by hand.

This is a best-effort project. There is no security support: the kernel
gets upstream fixes when its Asahi commit is moved.

## Building

```sh
scripts/build-srpms.sh                 # all SRPMs, in a Fedora 44 container (docker or podman)
scripts/build-srpms.sh apple-avd       # one
```

COPR builds the same SRPMs through `.copr/Makefile`. Maintainer guide:
[docs/maintainer-guide.md](docs/maintainer-guide.md); releases:
[docs/release-process.md](docs/release-process.md).

## Documentation

Every patch and patched package has a document in [docs/](docs/README.md):
what it does, why, how it was tested and its provenance. The index maps
each patch file to its document. New patches come with one
([CONTRIBUTING.md](CONTRIBUTING.md)). Contributions are welcome, including
AI-assisted ones (also in CONTRIBUTING.md). Measured results:
[docs/benchmarks.md](docs/benchmarks.md).

## Credits

- Anees Iqbal ([steelbrain](https://github.com/steelbrain)): the original
  macOS-on-Asahi-KVM work, the first demonstration that macOS guests need
  Apple's PAuth virtualization state (kernel patch 0001 is an independent
  implementation of it from `plus4`), and Reims, the paravirtual GPU in
  reims-vgpu-backend.
- The m1n1 developers: the Apple PAuth register definitions 0001 is
  written from.
- The Asahi Linux contributors and the Fedora Asahi SIG: the kernel tree
  (including Sven Peter's Thunderbolt/USB4 series), the AVD driver, and the
  `@asahi` packages and configuration this project builds on. The Fedora
  kernel maintainers: `kernel.spec` and Fedora's kernel patches.
- The Mesa developers: the Asahi Vulkan driver.
- The QEMU developers: QEMU and its `vmapple` machine.

Details: [CREDITS.md](CREDITS.md).

## Licence

GPL-2.0-only ([LICENSE](LICENSE)) for this repository's own files. The
packages contain other projects' code under their licences:
[LICENSING.md](LICENSING.md).
