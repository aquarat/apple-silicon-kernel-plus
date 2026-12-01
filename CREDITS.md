# Credits

This project packages and patches other people's work.

## Kernel

- **The Asahi Linux contributors**: the
  [AsahiLinux/linux](https://github.com/AsahiLinux/linux) kernel tree this
  project's kernel is built from (its `asahi-wip` branch), with the Apple
  silicon drivers and device trees. This includes **Sven Peter**'s
  Thunderbolt/USB4 series for Apple silicon and the work it builds on;
  the authorship of every change is in the tree's commits, and this
  project's patch files do not restate it.
- **Fedora Asahi SIG**: the Fedora Asahi Remix kernel and the
  `@asahi/kernel` COPR, whose configuration choices (`packages/kernel/configs/asahi-*.config`),
  16k variant and module placement this project's kernel keeps.
- **Fedora's kernel maintainers**: `kernel.spec`, its scripts and configs,
  and Fedora's kernel patch, used from Fedora's kernel SRPM.
- **Anees Iqbal** ([steelbrain](https://github.com/steelbrain)): the work in
  [steelbrain/experiment-macOS-arm64-on-asahi-linux-arm64](https://github.com/steelbrain/experiment-macOS-arm64-on-asahi-linux-arm64)
  that first ran macOS guests under KVM on Asahi Linux, and first showed
  that they need Apple's PAuth virtualization state. Kernel releases up to
  `plus3` carried a rebase of his Linux 6.19 patch for it as 0001. From
  `plus4`, 0001 is an independent implementation
  ([docs/kvm-pauth-provenance.md](docs/kvm-pauth-provenance.md)); its
  commit message credits his discovery.
- **The m1n1 developers** ([AsahiLinux/m1n1](https://github.com/AsahiLinux/m1n1)):
  the register definitions and hypervisor setup of Apple's PAuth
  virtualization registers that kernel patch 0001 is written from.
- Kernel patches 0001 (Apple PAuth virtualization state), 0002
  (no-syndrome MMIO emulation) and 0003 (atlantic AQC113 unicast filter
  fix) are this project's work.

## apple-avd

The driver is the Asahi Linux AVD driver as the Asahi kernel tree has it
(copyright the Asahi Linux contributors, Eileen Yoon and the authors named
in each file, which also include Collabora, Rockchip, Google, Samsung and
the Alliance for Open Media). This project adds four fixes.

## apple-ave

[aquarat/apple-m-series-ave-driver](https://github.com/aquarat/apple-m-series-ave-driver).
Its t8103 (M1) support is based on a port by GitHub user henriSchulz, as its
sources note.

## mesa-honeykrisp-plus

The Mesa developers, in particular the authors of the Asahi Vulkan driver
(Honeykrisp). The package builds a branch of this project's Mesa fork: the
`coopmat` series ([docs/mesa-coopmat.md](docs/mesa-coopmat.md)) and this project's commits for macOS
guests (16-bit varyings, dma-buf import failure, rasterization-order
attachment access).

## qemu-vmapple and reims-vgpu-backend

- The QEMU developers, including the `vmapple` machine in upstream QEMU,
  and Mohamed Mediouni's vmapple series for recent macOS releases, which
  the QEMU fork carries.
- Reims, the paravirtual GPU (reims-vgpu-backend), is
  [steelbrain-bot/reims-vgpu](https://github.com/steelbrain-bot/reims-vgpu)
  by Anees Iqbal and contributors; all credit for the device, its design and
  the Metal-to-Vulkan path goes to its authors. This project builds the
  forks [aquarat/reims-vgpu](https://github.com/aquarat/reims-vgpu),
  [aquarat/qemu-reims-vgpu](https://github.com/aquarat/qemu-reims-vgpu) and
  [aquarat/metal2vulkan](https://github.com/aquarat/metal2vulkan), which add
  what an Asahi Linux host needs.
- Izzy Mansurov (sapoepsilon, [omvm](https://github.com/sapoepsilon/omvm))
  found that Reims' 256-byte linear-texture alignment crashes the guest's
  icon service
  ([aquarat/apple-macos-arm64-vm-guest#1](https://github.com/aquarat/apple-macos-arm64-vm-guest/issues/1)).
- The authors of the Rust crates vendored into the reims-vgpu-backend
  SRPM; each crate's licence file names them.

## Firmware tooling

`apple-ave-fetch-firmware` and `ave_fwgen.py` (from the AVE driver
repository) were written for this project and use only Python's standard
library: their Image4/DER reader and their ZIP reader over local files and
HTTP range requests (the `RemoteZip` class) are their own code, not taken
from other projects. They are inspired by, and do the same jobs as,
[pyimg4](https://github.com/m1stadev/PyIMG4) and
[python-remotezip](https://github.com/gtsystem/python-remotezip), which the
AVE driver repository's research tools used to obtain and unpack Apple's
files; reading only the needed members of an IPSW with range requests is
also how the Asahi Linux installer fetches macOS firmware.
