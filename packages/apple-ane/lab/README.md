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

The first patch alone is the historical observe build. Apply
`0002-j314c-active-sid0.patch` on top for the active trial. It corrects the
all-stream enable in paging attach, samples all three banks again before
the first write, requires no valid TTBRs and no pending error/busy command,
and records the packed remap registers. Only SID 0 is blocked, installed
and routed directly. A fault in one of these providers is reported but not
acknowledged. Older J314c loader trees with the exact 16 KiB PMGR syscon
window use the verified 7.3.4 size on the private copy only.

The six multiply/add outputs were exact. The trial nevertheless failed the
no-fault criterion: stream 15 faulted on the middle bank. Do not infer that
stream isolation has been qualified or use this as a production driver.

`0003-j314c-middle-sid15.patch`, after 0002, is the shared-table trial.
Its fourth consumer specifier selects SID 15 on the middle bank only. Each
selected stream gets the same paging root as SID 0, with direct translation.
The handler rate-limits the log and acknowledges the latched error. No mapping
was added for `0x7f100000`. Six exact multiply/add jobs produced six IRQs and
six `NO PMD FOR IOVA` reports at that address, one during each invocation.
This replaced the earlier `NO TTBR` and the repeated interrupts; it did not
resolve the underlying access. Sustained benchmarking was not qualified.

**Scratch-page follow-up:** with the same three kernel patches and the
updated client, `lab_enable=1 lab_scratch=1` reserves and maps one private
16 KiB page at the observed `0x7f100000`. The root-only `lab_page` binary
attribute accepts full-page fills of zeros or `0xa5` and reads back that
page. It is absent by default. All twelve single-command invocations
were bit-exact and left every byte unchanged. The full resident comparison
ended at 503,052 ANE completions with zero shared DART fault IRQs. See the
[scratch-page decision](../../../docs/decisions/261203-023833-01-h13-scratch-page.md).
