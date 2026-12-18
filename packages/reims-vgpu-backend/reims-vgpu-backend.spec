# SPDX-License-Identifier: GPL-2.0-only
# reims-vgpu-backend: the Reims paravirtual GPU for macOS guests, as its own
# program. qemu-vmapple's apv-gpu-proxy device connects to it over a unix
# socket and hands it the guest RAM (a shared memfd) and eventfds; it runs
# the guest's Metal work on the host's Vulkan driver through metal2vulkan.
# Built as the macOS VM stack's `MODE=oop scripts/build-qemu.sh` builds it:
# github.com/aquarat/reims-vgpu at reims_commit,
# `cargo build --release -p reims-vgpu-backend`.
#
# Installed beside qemu-vmapple: /usr/libexec/qemu-vmapple/reims-vgpu-backend
# (also /usr/bin/reims-vgpu-backend). It contains no QEMU code.
#
# The SRPM carries every source (scripts/make-srpm.sh): Reims, and the Rust
# crates from `cargo vendor` (the metal2vulkan git dependency included). The
# build needs no network.
%global reims_commit a11fc4a7ec9cfe78cdc428f714b002e3a31d5d55
%global reims_date   20261206
%global reims_short  %(c=%{reims_commit}; echo ${c:0:12})
%global crate_version 0.1.0
# apv-gpu-proxy protocol version (APV_PROXY_VERSION in the protocol header;
# make-srpm.sh checks it). qemu-vmapple must speak the same version.
%global apv_protocol 1

Name:           reims-vgpu-backend
Version:        %{crate_version}^%{reims_date}git%(c=%{reims_commit}; echo ${c:0:7})
Release:        1%{?dist}
Summary:        Reims paravirtual GPU for macOS guests, as a separate process
# Reims: LICENSE and README say LGPL-3.0-or-later, as does the backend
# crate's Cargo.toml; the other Reims crates' Cargo.toml say
# GPL-2.0-or-later. reims-vgpu-proxy-wire: MIT. metal2vulkan:
# LGPL-3.0-or-later. Linked crates (cargo tree, normal dependencies, no
# proc-macros; LICENSE.dependencies in the package lists each): mostly
# MIT OR Apache-2.0; winit, spirv, ab_glyph and others Apache-2.0 only;
# tiny-skia BSD-3-Clause, arrayref BSD-2-Clause, libloading ISC. Together:
# distributable under GPL-3.0-or-later terms (LICENSING.md). make-srpm.sh
# refuses a crate whose licence is missing here.
License:        LGPL-3.0-or-later AND GPL-2.0-or-later AND Apache-2.0 AND BSD-2-Clause AND BSD-3-Clause AND ISC AND MIT AND (MIT OR Apache-2.0) AND (Apache-2.0 OR MIT OR Zlib) AND (Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT) AND (BSD-2-Clause OR Apache-2.0 OR MIT)
URL:            https://github.com/aquarat/apple-silicon-kernel-plus
Source0:        reims-vgpu-%{reims_short}.tar.xz
Source1:        reims-vgpu-%{reims_short}-vendor.tar.xz
Source2:        %{name}-%{version}-extra.tar.xz
ExclusiveArch:  aarch64

BuildRequires:  cargo
BuildRequires:  rust
BuildRequires:  cargo-rpm-macros
BuildRequires:  gcc
BuildRequires:  pkgconf-pkg-config
BuildRequires:  vulkan-loader-devel
BuildRequires:  wayland-devel
BuildRequires:  libxkbcommon-devel
BuildRequires:  util-linux-core

# The Vulkan loader is opened at run time (ash), so there is no automatic
# dependency on it.
Requires:       vulkan-loader
# metal2vulkan validates every translated shader with spirv-val, run as a
# program (METAL2VULKAN_SPIRV_VAL names another one); without it every
# pipeline fails and the guest's screen stays black.
Requires:       spirv-tools
# The login window needs fragment shader interlock and multisampled
# framebuffer fetch needs rasterization-order attachment access: the
# honeykrisp-plus branch build of mesa-honeykrisp-plus has both.
Recommends:     mesa-honeykrisp-plus >= 27.0.0~devel^20261201git574163f
Provides:       apv-gpu-proxy-backend = %{apv_protocol}
# The crates linked into the binary, from Cargo.lock (make-srpm.sh fills
# these in from `cargo tree`).
# @BUNDLED_CRATES@

%description
Reims, a paravirtual GPU for macOS guests, as its own program: it serves
qemu-vmapple's apv-gpu-proxy device over a unix socket, shared memory and
eventfds, and runs the guest's Metal work on the host's Vulkan driver
(metal2vulkan translates the shaders). A crash in the host GPU driver ends
only this process; QEMU stops the guest with the reason.

Built from github.com/aquarat/reims-vgpu (commit %{reims_short}), which is
steelbrain-bot/reims-vgpu with Asahi Linux host changes. Use it with
mesa-honeykrisp-plus (VK_DRIVER_FILES): stock Honeykrisp aborts on shaders
macOS 26 guests use, and lacks the fragment shader interlock and
rasterization-order attachment access some of their passes need.

%prep
%setup -q -n reims-vgpu-%{reims_short} -a 1 -a 2
cp -p crates/reims-vgpu-proxy-wire/LICENSE LICENSE.reims-vgpu-proxy-wire
# This package's README beside Reims' own.
cp -p %{name}-%{version}-extra/README.md README.package.md

%build
export CARGO_HOME=$PWD/.cargo-home CARGO_NET_OFFLINE=true CARGO_INCREMENTAL=0
export CARGO_BUILD_JOBS=%{_smp_build_ncpus}
mkdir -p "$CARGO_HOME"
sed "s|@VENDOR@|$PWD/cargo-vendor/vendor|" cargo-vendor/config.toml > "$CARGO_HOME/config.toml"
export RUSTFLAGS="%{build_rustflags}"
cargo build --frozen --release -p reims-vgpu-backend
# The licence of every crate linked into the binary, and their licence files.
cargo tree --frozen -p reims-vgpu-backend -e no-build,no-dev,no-proc-macro \
    --prefix none --format '{p}: {l}' | sed 's/ (\*)$//' | sort -u > LICENSE.dependencies
mkdir -p crate-licenses
cargo tree --frozen -p reims-vgpu-backend -e no-build,no-dev,no-proc-macro \
    --prefix none --format '{p}' | sed 's/ (\*)$//' | awk '{ sub(/^v/, "", $2); print $1 "-" $2 }' |
    sort -u | while read -r c; do
        d=cargo-vendor/vendor/$c
        test -d "$d" || continue
        for f in "$d"/LICENSE* "$d"/LICENCE* "$d"/COPYING* "$d"/NOTICE* "$d"/UNLICENSE*; do
            test -f "$f" || continue
            mkdir -p "crate-licenses/$c"
            cp -p "$f" "crate-licenses/$c/"
        done
    done

%install
install -Dpm0755 target/release/reims-vgpu-backend \
    %{buildroot}%{_libexecdir}/qemu-vmapple/reims-vgpu-backend
mkdir -p %{buildroot}%{_bindir}
ln -s ../libexec/qemu-vmapple/reims-vgpu-backend %{buildroot}%{_bindir}/reims-vgpu-backend
# Many crates ship the same licence text: one copy, hard-linked.
mkdir -p %{buildroot}%{_licensedir}/%{name}
cp -a crate-licenses %{buildroot}%{_licensedir}/%{name}/
hardlink -q -c %{buildroot}%{_licensedir}/%{name}/crate-licenses

%check
b=%{buildroot}%{_libexecdir}/qemu-vmapple/reims-vgpu-backend
# Its own program: no QEMU code, and it speaks the protocol version above.
grep -q '^#define APV_PROXY_VERSION %{apv_protocol}u$' \
    crates/reims-vgpu-proxy-wire/include/apv-gpu-proxy-protocol.h
if nm -D $b | grep -E ' (qemu_|qdev_|object_new)'; then exit 1; fi
# A usage error, not a crash, without arguments.
if $b > usage.txt 2>&1; then exit 1; fi
grep -q -- '--socket' usage.txt

%files
%license LICENSE LICENSE.reims-vgpu-proxy-wire LICENSE.dependencies
%license %{_licensedir}/%{name}/crate-licenses
%license %{name}-%{version}-extra/LICENSING.md
%doc README.package.md README.md README.asahi.md
%{_bindir}/reims-vgpu-backend
%dir %{_libexecdir}/qemu-vmapple
%{_libexecdir}/qemu-vmapple/reims-vgpu-backend

%changelog
* Fri Dec 18 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261206gita11fc4a-1
- reims-vgpu a11fc4a: two use-after-free fixes. When a GPU allocation ran out
  of memory, the reclaim could destroy images that the compute dispatch or
  draw being prepared was already using (its sampled and storage images, its
  depth/stencil attachment), and the backend crashed in the Vulkan driver or
  in malloc. macOS 26.6 guests hit both during long UI test runs
- Compute storage images whose contents are already back in guest memory are
  kept up to 128 MiB, and heap textures are freed with their object or task,
  so the driver heap fills less often

* Tue Dec 01 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261201git036bd97-2
- Packaging only: recommends mesa-honeykrisp-plus
  27.0.0~devel^20261201git574163f or later, the build from aquarat/mesa
  honeykrisp-plus

* Tue Dec 01 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261201git036bd97-1
- reims-vgpu 036bd97 (metal2vulkan b660c6b): a macOS 26.4 guest draws a
  complete login window and an iOS 26.4 simulator home screen with correct
  icons. Since 3db7ff2: sRGB compute and fragment storage, two-plane XR10
  surfaces, raster order groups through fragment shader interlock, primitive
  restart, Metal's natural struct layouts, served mip pyramids (the
  simulator's blurred glass), multisampled framebuffer fetch on drivers with
  rasterization-order attachment access, and the task-unmap (0x22) contract
- Requires spirv-tools (metal2vulkan runs spirv-val on every shader);
  recommends the mesa-honeykrisp-plus build with interlock and ordered
  access

* Tue Nov 17 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261110git3db7ff2-2
- Source only, the binary is unchanged: the SRPM no longer carries Reims'
  README screenshots of macOS or its tests' shaders compiled with Apple's
  Metal toolchain, nor the vendored crates' prebuilt binaries (Windows
  import libraries, wasm runtime objects, test DLLs); every vendored crate's
  licence is now checked, not only the linked ones'.

* Tue Nov 10 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261110git3db7ff2-1
- reims-vgpu 3db7ff2: blits into and out of a texture laid over a buffer
  (newTextureWithDescriptor:offset:bytesPerRow:) work at any row pitch;
  they were refused (view_desc_decode) and left the destination unwritten.

* Tue Nov 10 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261110git41b6255-1
- reims-vgpu 41b6255: the linear-texture alignment (device-info keys 13
  and 40) is Apple's 16 bytes, not 256, so the guest's Metal validation no
  longer aborts clients (iconservicesagent's icon renders) whose
  buffer-backed texture rows are 16-aligned. Found by Izzy Mansurov
  (sapoepsilon), aquarat/apple-macos-arm64-vm-guest#1.

* Tue Oct 20 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.1.0^20261019git2677a20-1
- First release: reims-vgpu 2677a20 (40c5bc1 with a README change), the
  out-of-process device for qemu-vmapple's apv-gpu-proxy (protocol 1), with
  metal2vulkan 6406b8e. The display refresh-rate cap
  (REIMS_VGPU_MAX_REFRESH_HZ, default 60) and opt-in surface pacing
  (REIMS_VGPU_FRAME_PACING).
