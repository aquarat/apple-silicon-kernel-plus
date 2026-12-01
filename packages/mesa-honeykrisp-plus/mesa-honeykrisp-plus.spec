# SPDX-License-Identifier: GPL-2.0-only
# mesa-honeykrisp-plus: Mesa's Asahi Vulkan driver (Honeykrisp) for the
# paravirtual GPU of macOS guests, installed in its own prefix next to the
# system Mesa. Nothing in /usr/lib64 or /usr/share/vulkan/icd.d is touched;
# programs use it only when VK_DRIVER_FILES points at its ICD file. See
# README.md.
#
# Source: github.com/aquarat/mesa, branch honeykrisp-plus (the fork's default
# branch), pinned to mesa_commit. make-srpm.sh fetches exactly that commit and
# refuses it unless its tree is mesa_tree and its VERSION file is
# mesa_version. It is coopmat-27 5956a5be4777 (Mesa main mesa_base,
# 27.0.0-devel, plus this project's 42-commit Honeykrisp compute series,
# including VK_EXT_fragment_shader_interlock and VK_KHR_cooperative_matrix),
# the five macOS-guest commits (16-bit varyings, dma-buf import failure,
# colour rasterization-order attachment access), OpenCL/BO-cache work and a
# Rusticl adaptation. It does not follow Fedora's Mesa version (README.md,
# "Version drift").
%global mesa_commit  574163f607d1a7e3fa90d7a5765ce69357324301
%global mesa_tree    4e5d727739f10c633a21ca5763e200cd7fe27c60
%global mesa_date    20261201
%global mesa_version 27.0.0-devel
%global mesa_base    23732583a81cf342daa311e46afcf6d05012fae1
%global mesa_short   %(c=%{mesa_commit}; echo ${c:0:12})

%global askp_prefix %{_libdir}/apple-silicon-kernel-plus/mesa
%global icd %{askp_prefix}/share/vulkan/icd.d/asahi_icd.%{_target_cpu}.json

# A private copy: provide nothing that other packages could pick up.
%global __provides_exclude_from ^%{askp_prefix}/.*$

Name:           mesa-honeykrisp-plus
Version:        27.0.0~devel^%{mesa_date}git%(c=%{mesa_commit}; echo ${c:0:7})
Release:        1%{?dist}
Summary:        Mesa Asahi Vulkan driver for macOS guests, installed beside the system Mesa
License:        MIT
URL:            https://github.com/aquarat/apple-silicon-kernel-plus
Source0:        mesa-honeykrisp-plus-%{mesa_short}.tar.xz
Source1:        honeykrisp-plus
ExclusiveArch:  aarch64

BuildRequires:  meson >= 1.4.0
BuildRequires:  ninja-build
BuildRequires:  gcc
BuildRequires:  gcc-c++
BuildRequires:  bison
BuildRequires:  flex
BuildRequires:  python3-devel
BuildRequires:  python3-mako
BuildRequires:  python3-pycparser
BuildRequires:  python3-pyyaml
BuildRequires:  python3-packaging
BuildRequires:  kernel-headers
BuildRequires:  systemd-devel
BuildRequires:  pkgconfig(libdrm) >= 2.4.133
BuildRequires:  pkgconfig(expat)
BuildRequires:  pkgconfig(zlib) >= 1.2.3
BuildRequires:  pkgconfig(libzstd)
BuildRequires:  pkgconfig(libelf)
BuildRequires:  llvm-devel >= 7.0.0
BuildRequires:  clang-devel
BuildRequires:  pkgconfig(libclc)
BuildRequires:  pkgconfig(SPIRV-Tools)
BuildRequires:  pkgconfig(LLVMSPIRVLib)
BuildRequires:  vulkan-headers
BuildRequires:  glslang
BuildRequires:  pkgconfig(vulkan)
BuildRequires:  python3

Requires:       vulkan-loader

%description
Mesa's Vulkan driver for Apple M1/M2 GPUs (Honeykrisp) for the paravirtual
GPU of macOS guests (qemu-vmapple, reims-vgpu-backend), from the
honeykrisp-plus branch of github.com/aquarat/mesa (commit %{mesa_short},
%{mesa_version}). Over Mesa main it carries fixes for 16-bit varyings in
shaders translated from Metal, fragment shader interlock (which the macOS
login window's compositor needs), a dma-buf import fix, and colour
rasterization-order attachment access (which Metal's framebuffer fetch on
multisampled targets needs). The branch also has the cooperative-matrix
compute series of mesa-coopmat and OpenCL work, which are inactive for
Vulkan graphics.

It is installed in its own directory under %{_libdir} and does not
replace the system Mesa. Programs use it only when VK_DRIVER_FILES names
its ICD file, or when started through the wrapper: honeykrisp-plus <command>
(honeykrisp-plus alone prints the VK_DRIVER_FILES value).

Built without window-system integration (no X11/Wayland surfaces), as the
macOS guest stack uses it: rendering is off-screen.

%prep
%autosetup -n mesa-honeykrisp-plus-%{mesa_short}
test "$(cat VERSION)" = "%{mesa_version}"

%build
%set_build_flags
meson setup %{_vpath_builddir} \
    --prefix=%{askp_prefix} --libdir=lib --datadir=share --sysconfdir=%{_sysconfdir} \
    --buildtype=release -Db_ndebug=true \
    -Dvulkan-drivers=asahi -Dgallium-drivers= -Dplatforms= -Dglx=disabled \
    -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled \
    -Dgles2=disabled -Dllvm=enabled -Dvideo-codecs= -Dtools= \
    -Dbuild-tests=false -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled
%ninja_build -C %{_vpath_builddir}

%install
DESTDIR=%{buildroot} meson install -C %{_vpath_builddir} --no-rebuild
# Only the Vulkan driver, its ICD file and its drirc defaults are wanted.
rm -rf %{buildroot}%{askp_prefix}/include %{buildroot}%{askp_prefix}/lib/pkgconfig
test -f %{buildroot}%{icd}
install -D -m 0755 %{SOURCE1} %{buildroot}%{_bindir}/honeykrisp-plus
sed -i 's|@ICD@|%{icd}|' %{buildroot}%{_bindir}/honeykrisp-plus
cat > %{buildroot}%{askp_prefix}/PROVENANCE <<EOF
package:  %{name}-%{version}-%{release}
source:   https://github.com/aquarat/mesa branch honeykrisp-plus
commit:   %{mesa_commit} (%{mesa_date})
tree:     %{mesa_tree}
upstream: Mesa main %{mesa_base} (%{mesa_version})
EOF

%check
# The ICD file must name the driver in this prefix, not a system path.
python3 -I - %{buildroot}%{icd} %{askp_prefix}/lib/libvulkan_asahi.so <<'EOF'
import json, sys
icd = json.load(open(sys.argv[1]))
path = icd["ICD"]["library_path"]
if path != sys.argv[2]:
    sys.exit(f"ICD library_path is {path}, expected {sys.argv[2]}")
EOF
test -x %{buildroot}%{askp_prefix}/lib/libvulkan_asahi.so
grep -q '^ICD=%{icd}$' %{buildroot}%{_bindir}/honeykrisp-plus
# Nothing outside the package's own directory and the wrapper (debug files
# go to the -debuginfo/-debugsource subpackages).
test -z "$(cd %{buildroot} && find . ! -type d ! -path '.%{askp_prefix}/*' \
    ! -path '.%{_bindir}/honeykrisp-plus' ! -path './usr/lib/debug/*' ! -path './usr/src/debug/*')"

%files
%license docs/license.rst
%{_bindir}/honeykrisp-plus
%dir %{_libdir}/apple-silicon-kernel-plus
%{askp_prefix}/

%changelog
* Tue Dec 01 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 27.0.0~devel^20261201git574163f-1
- aquarat/mesa honeykrisp-plus 574163f607d1, the fork's consolidated default
  branch: coopmat-27 5956a5be4777 (Mesa main 23732583a81c, 27.0.0-devel,
  with the 42-commit Honeykrisp compute series: sample interlock,
  cooperative matrices, the light dependency barrier) plus the five
  macOS-guest commits rebased (eca5e0ea961, 4571e2e550d, b5397fbf24b,
  89669deebc5, d35855b7c24), OpenCL/BO-cache commits (a47ad3cd38f,
  6ad82fa26a7, 472f810f539, fa93577d71e, 129f7ad8d5d; 6da073a0d16 partially
  unrolls counted loops in the shared NIR/AGX compiler) and a Rusticl
  BitFlags adaptation (89f50dc5a6d)
- Validated on an M1 Max with a local build of the same commit: interlock,
  ordered access and cooperative matrices reported; dEQP-VK
  rasterization-order access 96 pass/184 unsupported/0 fail,
  fragment_shader_interlock 192/384/0, cooperative_matrix 540 pass/0 fail
  with no per-case difference from coopmat-27; Reims' GPU suites pass; a
  macOS guest UI test passed with no multisample refusals and the login
  window complete

* Tue Dec 01 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 26.3.0~devel^20261201gitf086df2-1
- Built from aquarat/mesa reims-hk-roa f086df291d13 instead of Fedora's
  26.2.4 tarball with patches: coopmat 20e478a1ab11 (Mesa main 063a4640270b,
  26.3.0-devel, with this project's Honeykrisp series, including
  VK_EXT_fragment_shader_interlock at sample granularity, which the macOS
  login window's compositor pass needs), the former patches 0001 and 0002
  and the guest repository's 0003 (fail dma-buf imports instead of aborting)
  as commits, and colour rasterization-order attachment access (30a943fc91b,
  f086df291d1), which serves Metal framebuffer fetch on multisampled targets
- The prefix and the honeykrisp-plus wrapper are unchanged; the version no
  longer follows Fedora's mesa-vulkan-drivers

* Sun Oct 11 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 26.2.4-2
- 0002 (narrow 16-bit flat fragment inputs from their 32-bit coefficients)
  is validated: in production on the macOS CI runner's GPU slot with the
  Reims rendering fixes, which reach it on every Skia/Compose app. Needed
  by qemu-vmapple 11.1.50^20261011git51c70eb and later

* Sat Oct 10 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 26.2.4-1
- First release: Mesa 26.2.4 Asahi Vulkan driver with 0001 (widen 16-bit
  varyings before st_vary) and 0002 (narrow 16-bit flat fragment inputs);
  0002 is still being validated
