# SPDX-License-Identifier: GPL-2.0-only
%global debug_package %{nil}
Name:           apple-ane-lab
Version:        0.5.14.1
Release:        1%{?dist}
Summary:        Experimental M1 Max Neural Engine module sources
License:        GPL-2.0-only AND MIT
URL:            https://github.com/joshuaswarren/omarchy-ane
Source0:        %{name}-%{version}.tar.xz
ExclusiveArch:  aarch64
Requires:       dkms

%description
Source-only lab package for the first Neural Engine on M1 Max. Build for
an explicit test kernel with DKMS. Installation does not register, build
or load a module or change any boot files.

%prep
%autosetup

%build
# The module is built against the operator-selected kernel.

%install
install -d %{buildroot}%{_usrsrc}/%{name}-%{version}
cp -a driver/. %{buildroot}%{_usrsrc}/%{name}-%{version}/
install -pm0644 dkms.conf %{buildroot}%{_usrsrc}/%{name}-%{version}/
cp -p driver/LICENSE LICENSE.omarchy-ane

%files
%doc README.md
%license LICENSE LICENSE.omarchy-ane
%{_usrsrc}/%{name}-%{version}

%changelog
* Wed Dec 02 2026 aquarat <3090997+aquarat@users.noreply.github.com> - 0.5.14.1-1
- Stage an opt-in H13 lab module for 16K Asahi 7.3.4 kernels.
