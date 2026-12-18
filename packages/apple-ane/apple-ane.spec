# SPDX-License-Identifier: GPL-2.0-only
%global debug_package %{nil}
Name:           apple-ane
Version:        0.5.14.9
Release:        1%{?dist}
Summary:        Opt-in M1 Pro and Max Neural Engine driver (DKMS source)
License:        GPL-2.0-only AND MIT
URL:            https://github.com/joshuaswarren/omarchy-ane
Source0:        %{name}-%{version}.tar.xz
BuildArch:      noarch
BuildRequires:  systemd-rpm-macros
Requires:       dkms
Requires:       make
Requires:       gcc
Recommends:     kernel-16k-devel

%description
Source-only package for the first Neural Engine on M1 Pro and Max. Build for
an explicit kernel with DKMS. Installation does not register, build
or load a module or change any boot files.

%prep
%autosetup

%build
# The module is built against the operator-selected kernel.

%install
src=%{buildroot}%{_usrsrc}/apple-ane-%{version}
install -d "$src"
cp -a driver/. "$src/"
chmod -R u=rwX,go=rX "$src"
install -pm0644 dkms.conf "$src/"
install -Dpm0644 apple-ane-j314s.service %{buildroot}%{_unitdir}/apple-ane-j314s.service
cp -p driver/LICENSE LICENSE.omarchy-ane

%files
%doc README.md
%license LICENSE LICENSE.omarchy-ane LICENSING.md
%{_usrsrc}/apple-ane-%{version}
%{_unitdir}/apple-ane-j314s.service

%changelog
* Fri Dec 18 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.9-1
- Choose how a submit waits for completion (tm_wait, default unchanged): the
  1 us poll, or a sleep learned per program followed by a coarse poll.
  tm_wait_state reports what the wait did and how late completions were
  noticed.

* Fri Dec 18 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.8-3
- DKMS also builds for 16K Asahi 7.3.8 kernels (the kernel's 7.3.8
  rebase carries 0070-0075 unchanged); the source is unchanged.

* Thu Dec 10 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.8-2
- Build-require systemd-rpm-macros: COPR's build root does not define
  %%{_unitdir} without it (0.5.14.7-1 and 0.5.14.8-1 failed there).

* Thu Dec 10 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.8-1
- Performance level on the M1 Pro (T6000) as well: per-SoC level resources,
  and with perf_fixup=1 the driver supplies them when the device tree lacks
  them (the J314s tree m1n1 passes on).
- Optional sustained-busy policy (perf_sustain_ms, perf_window_ms): raise
  only once the engine has been busy that long within the window.

* Wed Dec 09 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.7-1
- Report per-client usage through DRM fdinfo: drm-engine-ane busy time,
  ane-jobs and the client's buffer memory (drm-total/shared/resident-memory).

* Mon Dec 07 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.6-1
- Admit the boot-level J314s engine with the T6000 three-bank DART topology.

* Sat Dec 05 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.5-1
- Optional busy-queue performance level (perf_level, default off): raise
  the engine's level while jobs arrive, release it perf_hold_ms (50) after
  the last job.
  Needs the J314c tree's dvfs/perf resources (kernel patch 0074).

* Sat Dec 05 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.4-2
- DKMS also builds for 16K Asahi 7.3.7 kernels (the kernel's 7.3.7
  rebase carries 0070-0073 unchanged); the source is unchanged.

* Fri Dec 04 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.4-1
- Accept event backlogs up to each event line's FIFO depth instead of
  failing above 64; report why a completion failed.

* Thu Dec 03 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.3-1
- Check DART readiness before restarting the H13 engine after sleep.

* Thu Dec 03 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.2-1
- Use scoped T6001 DARTs and reserve the observed SID 15 read target.

* Wed Dec 02 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.1-1
- Stage an opt-in H13 lab module for 16K Asahi 7.3.4 kernels.
