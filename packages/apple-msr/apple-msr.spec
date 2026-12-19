# SPDX-License-Identifier: GPL-2.0-only
# apple-msr: the Asahi kernel tree's Apple MSR scaler/colour-space converter
# driver with fixes, plus msr-overlay, as DKMS source. src/ is the in-tree
# driver of the kernel named below plus patches/. See README.md.
%global base_kernel 7.3.4-900.asahiwip.plus5.fc44

Name:           apple-msr
Version:        7.3.4.7
Release:        1%{?dist}
Summary:        Apple MSR scaler and colour-space converter driver (DKMS source)
License:        GPL-2.0-only
URL:            https://github.com/aquarat/apple-silicon-kernel-plus
Source0:        %{name}-%{version}.tar.xz
BuildArch:      noarch
BuildRequires:  systemd-rpm-macros

%description
The Apple MSR (memory-to-memory scaler and colour-space converter) V4L2
driver from the apple-silicon-kernel-plus kernel %{base_kernel}
(Asahi Linux kernel tree), with fixes and real scaling filters, and
msr-overlay, which adds the MSR node to a t6000/t6001/t8112 device tree that
lacks it. This is the source package; install dkms-apple-msr.

%package -n dkms-apple-msr
Summary:        Apple MSR scaler and colour-space converter driver, built by DKMS
Requires:       dkms
Requires:       gcc
Requires:       make
Recommends:     kernel-16k-devel
Provides:       apple-msr-kmod = %{version}-%{release}

%description -n dkms-apple-msr
The Apple MSR V4L2 mem2mem driver (scaling, colour-space and format
conversion between NV12/NV16/NV24/P010 and 8/10-bit RGB) as it ships in the
apple-silicon-kernel-plus kernel %{base_kernel}, plus:
- the hardware is programmed with the stride user space was given, so
  widths that are not a multiple of 16 bytes come out right; imported
  buffers may start at a data offset;
- a job whose completion interrupt never comes is failed by a watchdog
  instead of hanging the device, and a stray interrupt no longer oopses;
- the node's power domains (block and ASE core) are attached and follow
  runtime PM, with switches for the set-up steps of the platform driver;
- Lanczos polyphase filters (the driver had nearest neighbour), centred
  sampling and native 4:2:0 chroma: on an M2 NV12 scaling matches good
  software scalers and runs about 1.5x faster.
Works on M2 (t8112) and, with t600x=1, on the one M1 Max (t6001) tested.
M1 Pro and M1 Ultra are not tested.

msr-overlay adds the MSR node and its DART to the running device tree of a
t6000, t6001 or t8112 machine whose boot device tree has none (Asahi trees
before 7.3). apple-msr-overlay.service runs it at boot; it is not enabled by
default.

DKMS builds both for each installed 7.3.x kernel that has its -devel
package. The modules go to extra/; apple-msr is preferred to the in-tree
one (/usr/lib/depmod.d/apple-msr.conf).

%prep
%autosetup -n %{name}-%{version}

%build
# Nothing: DKMS builds the modules on the target system, per kernel.

%install
d=%{buildroot}%{_usrsrc}/apple-msr-%{version}
mkdir -p $d
cp -a src/. $d/
rm -f $d/.gitignore
# the table generators are shipped in patches/ (0004, 0010), not built by DKMS
rm -f $d/gen-msr-filters.py $d/gen-msr-gamma.py
sed 's/@VERSION@/%{version}/' dkms.conf > $d/dkms.conf
install -D -m 0644 depmod-apple-msr.conf %{buildroot}%{_prefix}/lib/depmod.d/apple-msr.conf
install -D -m 0755 files/msr-overlay-load %{buildroot}%{_libexecdir}/apple-msr/msr-overlay-load
install -D -m 0644 files/apple-msr-overlay.service %{buildroot}%{_unitdir}/apple-msr-overlay.service

%post -n dkms-apple-msr
dkms add -m apple-msr -v %{version} --rpm_safe_upgrade >/dev/null 2>&1 || :
for k in /lib/modules/*; do
    k=${k##*/}
    [ -d "%{_usrsrc}/kernels/$k" ] || continue
    # Output stays visible: a failed build must show in dnf's output.
    dkms install -m apple-msr -v %{version} -k "$k" || :
done
%systemd_post apple-msr-overlay.service

%preun -n dkms-apple-msr
%systemd_preun apple-msr-overlay.service
dkms remove -m apple-msr -v %{version} --all --rpm_safe_upgrade >/dev/null 2>&1 || :

%postun -n dkms-apple-msr
%systemd_postun apple-msr-overlay.service

%files -n dkms-apple-msr
%license LICENSE LICENSING.md
%doc README.md patches
%{_usrsrc}/apple-msr-%{version}/
%{_prefix}/lib/depmod.d/apple-msr.conf
%{_libexecdir}/apple-msr/
%{_unitdir}/apple-msr-overlay.service

%changelog
* Sat Dec 19 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.7-1
- Program the crop and compose rectangles (0011). They were accepted and
  ignored, so a 1080-line picture in a decoder's 1088-line buffer was
  scaled with its padding.
* Fri Dec 18 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.6-1
- The MSR works on an M1 Max: msr-overlay describes the t600x DART as
  apple,t8110-dart alone. It listed apple,t6000-dart first, as the Asahi
  tree does, which selects another register layout, so the DART was never
  set up and every job timed out. t600x stays opt-in (t600x=1).
* Thu Dec 03 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.5-1
- New 0010: the de-gamma and en-gamma tables are generated from the
  published curves (gen-msr-gamma.py) in the format the block reads them
  (de-gamma full scale at entry 1024, en-gamma 32 entries per octave with
  linear spacing inside). BT.709 NV12 to sRGB RGBA, which 0008 sends
  through the gamma stages, goes from 17 dB (too dark) to 34-39 dB, the
  same as without transfer functions. New 0009: debug messages with
  swapped v4l2_dbg() arguments.
* Thu Dec 03 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.4-1
- Review fixes: 0001's data_offset check is done in 64 bits (a large
  offset wrapped past it); 0002's watchdog numbers the jobs, and the
  interrupt handler claims a job before it looks up its context, so a run that is late
  for one job cannot fail the next one with the old context; new 0006
  limits frames to 16384 x 16384 (V4L2's 32-bit buffer sizes wrapped for
  larger RGB frames while the hardware got the full size); new 0007
  enforces the 16:1 scaling ratio limit (larger ratios were truncated in
  the step registers); new 0008 resolves default transfer functions
  before choosing the gamma stages.
* Thu Dec 03 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.3-1
- t600x unsupported: on an M1 Max every job still times out with every
  switch, alone and combined. New 0005: t600x nodes are bound only with
  t600x=1; msr-overlay-load acts on t8112 only.
* Wed Dec 02 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.2-1
- Works on M2 (t8112). 0003 replaced: power domains attached without links
  and linked by the driver, plus switches for the platform's set-up steps
  (ase_power, dma_tunables, macos_irq, id_latch; defaults = the
  configuration that works on t8112). New 0004: Lanczos polyphase filters
  (generated by gen-msr-filters.py), signed centred DDA start, native 4:2:0
  chroma, cubic chroma upsampling, Cb/Cr offset fix (quality=1, switchable).
  msr-overlay: t8112 node.
* Wed Dec 02 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 7.3.4.1-1
- First release: the kernel-7.3.4-900.asahiwip.plus5.fc44 driver (Asahi
  201be96df565) plus three fixes (stride, job watchdog, power domains)
  and msr-overlay (interrupt numbers corrected to the hardware's). Not
  usable yet: jobs time out on t6001 (docs/apple-msr.md).
