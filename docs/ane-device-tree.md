# Neural Engine device tree on M1 Max and M1 Ultra

The stock 7.3.4 tree has ANE power controllers but no device for the
engine or its DARTs. Describe one engine on T6001 and one per die on
T6002. The engine, all three DARTs and all six new power states per die
are disabled. T8112 gets only the three identifiable DARTs, also disabled.
This is a resource description; there is no board enablement or driver
in the patch.

## Resource contract

| Consumer | Resource |
|---|---|
| Engine | `apple,t6001-ane` or `apple,t6002-ane`, only on the corresponding SoC; one `engine` window, die-local address `0x285c04000`, length `0x24000`; one `ane` IRQ, AIC level-high line 770 on this die |
| Engine DMA | Three `iommus` entries in register-address order, stream 0 on each. Linux `apple-dart` owns all three banks and their shared level-high AIC line 771. The engine neither maps those windows nor masks their IRQ. |
| Engine power | Five genpd references: `ane_sys_cpu`, `ane_set1` through `ane_set4`, all on this die. SET1–4 each depend on BASE; BASE depends on SET0; SET0 depends on `ane_sys_cpu`. |
| Power-state readback | The parent of domain 0 (`ane_sys_cpu@2c8`, node name `power-controller@2c8`) is the die-local PMGR syscon. Six 32-bit state words at PMGR offsets `0xc000, 0xc008, …, 0xc028` can be read through its regmap; writes belong to genpd. No overlapping `set` MMIO resource or additional phandle. |
| DARTs on T6001/T6002 | `apple,t6000-dart`, three `0x4000` windows at die-local addresses `0x285800000`, `0x285810000`, `0x285820000`. First bank uses `ane_sys`, the other two `ane_sys_cpu`. |
| DARTs on T8112 | `apple,t8112-dart`, `apple,t8110-dart`, three `0x4000` windows at `0x26b800000`, `0x26b810000`, `0x26b820000`; level-high AIC line 521, power domain `ane_sys`. |

On T6002 the two sets of child addresses are identical. The `ranges` of
the second bus translate them by `0x2000000000` and the second AIC cell
selects die 1. The die-1 engine is therefore at physical `0x2285c04000`;
its IOMMUs and PMGR references must stay on die 1 too.

## Provenance

* **Restore-tree interface facts.** For J314c and J375d, compare builds
  22G74 and 26B131. Translate each ANE and DART `reg` through its bus
  `ranges`, follow the interrupt parent and IOMMU mapper (stream 0),
  and trace power gates to the PMGR devices and their parents. On both
  SoCs the die-0 engine aperture starts at `0x284000000` and spans
  `0x2000000`; its PMGR range ends just after the word at offset `0xc028`.
  The restore trees give **bounds**, not the location of the task manager
  within the aperture or the SET dependency order. For T8112 the DART
  resources agree on J413 (22G74) and J473 (22G74 and 26B131).
  A fourth `reg` on the DART group is not a fourth Linux IOMMU instance.
* **Public implementation and hardware evidence.** The
  [T600x overlay](https://github.com/joshuaswarren/omarchy-ane/blob/7a89630/packaging/dt/t600x-ane.dtsi)
  and [T6002 die-1 overlay](https://github.com/joshuaswarren/omarchy-ane/blob/7a89630/packaging/dt/t6002-ane-die1.dts)
  supply the narrower engine window, per-bank power requirements and
  SET dependency tree. Their J316c test supplies evidence independent
  of the J314c restore tree. SET5 would be outside the ANE's PMGR
  range and was reported to time out. The public overlays license their
  DTS as GPL-2.0+ OR MIT. The nodes here use that same licensing.
  [ane-linux-experiments](https://github.com/joshuaswarren/ane-linux-experiments)
  also records a suspended SET0 reading of 0 and a resumed reading of `0xf`
  on T6001. Its historical kernel branch `feature/t6001-ane-bind` at
  `9247b41` could not be retrieved directly; the comparison used the
  released overlay source at `7a8963096b49409a6a38c7df3358bccd457ab368`.
* **Linux representation.** The base is Asahi Linux
  `201be96df5654336bdcbe1da2103f193d7a0b940`. Its PMGR syscon already
  covers `0x1c000` bytes; neither its size nor its existing power states
  need changing. Its DART driver supports three DARTs per consumer and
  requests a shared fault IRQ. The DART compatibles, power-domain labels,
  interrupt cells and multi-die bus layout come from that tree.

## Limits and alternatives

The older [asahi-npu driver](https://github.com/aquarat/asahi-npu/blob/1ab46fd52aface5b121585e813a43b7883b43144/ane_drv.c)
maps DART registers in the consumer and expects a `dart` IRQ there. A
fallback compatible could let such a driver claim the device. These
nodes instead require a driver that uses Linux's IOMMU, genpd and regmap
interfaces. Do not enable a DART just to detect an engine: probe itself
touches hardware. There is no firmware load, PMP report enable, direct
DVFS or dashboard access, permanent power vote or reset sequence here.

* Only the first physical instance per die is described. The additional
  ANEs in unpruned T600x restore trees are not evidence of shipping units.
* T8112's ANE aperture and IRQ 520 are identifiable, but not a verified
  mailbox contract: the [published overlay](https://github.com/joshuaswarren/omarchy-ane/blob/7a89630/packaging/dt/t8112-ane.dts)
  explicitly calls its send-empty IRQ a lab choice. Do not assign that
  IRQ, expose the whole aperture over the DARTs, or use the T600x driver
  for this device.
* Neither T8103 nor T6000 has a restore tree in this comparison. Neither
  inherits a node. Published T8103 constants alone were not used.
* No hardware validation of this patch, including power transitions,
  IRQ handling, DART fault containment, firmware state, PMP interaction
  or suspend/resume. The existing PMP opt-in package checks stock DTB
  hashes; a changed DTB needs separate validation there.

## Build verification

Built the 15 T6000, T6001, T6002, T8103 and T8112 DTBs with arm64
Kbuild `defconfig`, first with the 7.3.4 plus7 series and then with
patch 0070. In the compiled trees, all three T6001 boards gain exactly
10 disabled nodes, the T6002 board gains 20 and the four T8112 boards
gain three each. Checked engine and DART windows, IRQ numbers and die
cells, DART stream IDs, power-domain ordering and ancestry, and bus ranges.
The two T6000 and five T8103 outputs are byte-identical to the baseline.
The J314c DTB also built with `-DAPPLE_USE_PMP`: the `pmp` alias
resolved and the ANE remained disabled (SHA-256
`282fba7fd9398642566229d34f39d18e9b7d92a506782da2b3e7f134fb877675`).

| Representative compiled DTB | SHA-256 with patch 0070, stock PMP configuration |
|---|---|
| `t6001-j314c.dtb` | `fbe31436cb4f084344cf5514b22cf226c9127afc0f2163aff97d33895c446344` |
| `t6002-j375d.dtb` | `be80ee05a85669c19b507443fb464b1644a115a296c97fcc6b0d4a7f8eead2fd` |
| `t8112-j473.dtb` | `b6878d1880af907f534f3f788f7809fd67d900f85da7a5e7bd464086a586ff48` |

Out of tree; no upstream submission or pull request.
