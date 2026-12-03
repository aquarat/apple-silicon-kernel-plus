# J314c H13 DART observation

`0001-j314c-ane-dart-observation.patch` is the experimental lab delta,
**not a release-series patch**. Apply it to the prepared plus7 7.3.4 source
after patch 0070 and the lab watchdog patch. The known configuration is the
plus7 16K config, with `CONFIG_APPLE_WATCHDOG=y`, `CONFIG_WATCHDOG_CORE=y`,
`CONFIG_APPLE_DART=m` and a unique kernel release. Build `vmlinuz.efi`,
`modules` and the sibling `driver/` against the same object tree.

`ane_lab=observe` selects the private unflatten input on J314c only.
`apple,t6001-ane-dart` has no generic fallback and no module alias. The
normal apple-dart driver does not match these nodes. After verifying the
one-shot recovery path, explicitly setting the root-only `ane_lab_armed`
parameter registers a separate platform driver. Observation keeps the banks
powered, records enable/control and four TTBR-slot masks per SID and exits
before reset, IRQ request or IOMMU registration. It never logs table addresses.
Observation is reboot-only: do not unload the provider or remove its supplies.

All three banks on the tested M1 Max rejected active admission. The included
active path is **unqualified**, not a supported way to run a model. Keep the
release DT disabled. In particular, do not remove a remap check because the
local TTBR-valid mask is zero.
