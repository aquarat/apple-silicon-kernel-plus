# M1 Max ANE lab module

The directory `driver/` is a standalone kbuild tree. It needs 16K Asahi
7.3.4 headers, DRM accel, apple-dart, regmap/syscon and genpd. See
[the port and its limits](../../docs/apple-ane-lab.md) and
[the device-tree contract](../../docs/ane-device-tree.md).

Build in the package tools container, outside the checkout:

```sh
cp -a driver "$work/ane"
make -C "$work/ane" KDIR="$kernel_devel"
modinfo "$work/ane/ane.ko"
```

For an SRPM and source-only binary RPM, from the repository root:

```sh
scripts/make-srpm.sh apple-ane "$out"
rpmbuild --rebuild "$out"/apple-ane-lab-*.src.rpm
```

The RPM has no scriptlets. Its DKMS source name/version is
`apple-ane-lab/0.5.14.1`; build and install manually for the selected
lab kernel only. Remove that DKMS entry before removing the package.
There is no modalias or automatic module registration: even with the
right enabled DT, `ane.ko` requires explicit `lab_enable=1`. Raw jobs
require `CAP_SYS_RAWIO` and a trusted client. No firmware, overlay,
model, or boot hook is installed.
