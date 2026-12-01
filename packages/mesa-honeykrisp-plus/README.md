# mesa-honeykrisp-plus

Mesa's Vulkan driver for Apple M1/M2 GPUs (Honeykrisp, `libvulkan_asahi.so`)
with this project's patches. It is a parallel install: it does not replace
the system Mesa, and nothing uses it unless asked to.

| path | what |
|---|---|
| `/usr/lib64/apple-silicon-kernel-plus/mesa/lib/libvulkan_asahi.so` | the driver |
| `/usr/lib64/apple-silicon-kernel-plus/mesa/share/vulkan/icd.d/asahi_icd.aarch64.json` | its ICD file, outside `/usr/share/vulkan/icd.d` |
| `/usr/bin/honeykrisp-plus` | runs a command with `VK_DRIVER_FILES` set to that ICD file |

```sh
honeykrisp-plus vulkaninfo --summary     # one command
honeykrisp-plus                          # prints VK_DRIVER_FILES=...
```

For the Reims GPU of macOS guests, set the same `VK_DRIVER_FILES` in the
environment of `reims-vgpu-backend`, the process that runs the GPU
(`honeykrisp-plus reims-vgpu-backend --socket ...`; see
[packages/qemu-vmapple](../qemu-vmapple/README.md)).

## What it carries

Since 26.3.0~devel^20261201gitf086df2 the package is built from a branch of
the project's Mesa fork, not from Fedora's tarball with patch files:
github.com/aquarat/mesa `reims-hk-roa` at `mesa_commit` in the spec
(`make-srpm.sh` checks the commit's tree and `VERSION`).

| part | what |
|---|---|
| base | the fork's `coopmat` branch at `20e478a1ab11`: Mesa main `063a4640270b` (26.3.0-devel) plus this project's Honeykrisp series, among it `VK_EXT_fragment_shader_interlock` at sample granularity, which the macOS login window's compositor pass needs (the series is described in [docs/mesa-coopmat.md](../../docs/mesa-coopmat.md)) |
| `a447769dd4e`, `dc23e123ec8` | asahi: widen 16-bit varyings before `st_vary`; narrow 16-bit flat fragment inputs (patches 0001 and 0002 before): [docs/honeykrisp-16bit-varyings.md](../../docs/honeykrisp-16bit-varyings.md) |
| `6ca65ab0c5a` | asahi: fail dma-buf imports instead of aborting (the guest repository's patch 0003): [docs/honeykrisp-dma-buf-import-failure.md](../../docs/honeykrisp-dma-buf-import-failure.md) |
| `30a943fc91b`, `f086df291d1` | asahi/hk: colour rasterization-order attachment access, for Metal framebuffer fetch on multisampled targets: [docs/honeykrisp-ordered-attachment-access.md](../../docs/honeykrisp-ordered-attachment-access.md) |

Branch `reims-guest` is the same without the ordered-access commits.

`vulkaninfo` through the wrapper shows the two features Reims looks for:

```sh
honeykrisp-plus vulkaninfo | grep -E 'fragmentShaderSampleInterlock|rasterizationOrderColorAttachmentAccess'
```

## Build

- Options: as `scripts/build-mesa-honeykrisp.sh` in
  [apple-macos-arm64-vm-guest](https://github.com/aquarat/apple-macos-arm64-vm-guest):
  Vulkan `asahi` only, no Gallium, no window systems (`-Dplatforms=`), LLVM
  on. Rendering is off-screen; there are no X11 or Wayland surfaces.
- `PROVENANCE` in the prefix records the branch, commit and tree.

## Version drift

The version is Mesa's `VERSION` at the pinned commit (26.3.0-devel), not
Fedora's `mesa-vulkan-drivers` (26.2.x for Fedora 44). The driver talks to
the kernel through the Asahi UAPI, which Mesa main and the fleet kernels
share; the build links the release's system libraries. To move it: rebase
`reims-hk-roa` (and `reims-guest`) on a newer `coopmat` or Mesa main, test
with macOS guests, then set `mesa_commit`, `mesa_tree`, `mesa_date`,
`mesa_version`, `mesa_base` and `Version` in the spec, `Release: 1`, and a
changelog entry (docs/maintainer-guide.md).
