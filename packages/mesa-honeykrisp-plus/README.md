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
the project's Mesa fork, not from Fedora's tarball with patch files. Since
27.0.0~devel^20261201git574163f that branch is
github.com/aquarat/mesa `honeykrisp-plus`, the fork's consolidated default
branch, at `mesa_commit` in the spec (`make-srpm.sh` checks the commit's
tree and `VERSION`).

| part | what |
|---|---|
| base | the fork's `coopmat-27` branch at `5956a5be4777`: Mesa main `23732583a81c` (27.0.0-devel) plus this project's 42-commit Honeykrisp compute series, among it `VK_EXT_fragment_shader_interlock` at sample granularity (which the macOS login window's compositor pass needs), `VK_KHR_cooperative_matrix` and the light dependency barrier ([docs/mesa-coopmat.md](../../docs/mesa-coopmat.md)) |
| `eca5e0ea961`, `4571e2e550d` | asahi: widen 16-bit varyings before `st_vary`; narrow 16-bit flat fragment inputs (patches 0001 and 0002 before): [docs/honeykrisp-16bit-varyings.md](../../docs/honeykrisp-16bit-varyings.md) |
| `b5397fbf24b` | asahi: fail dma-buf imports instead of aborting (the guest repository's patch 0003): [docs/honeykrisp-dma-buf-import-failure.md](../../docs/honeykrisp-dma-buf-import-failure.md) |
| `89669deebc5`, `d35855b7c24` | asahi/hk: colour rasterization-order attachment access, for Metal framebuffer fetch on multisampled targets: [docs/honeykrisp-ordered-attachment-access.md](../../docs/honeykrisp-ordered-attachment-access.md) |
| `a47ad3cd38f`, `6ad82fa26a7`, `472f810f539`, `6da073a0d16`, `fa93577d71e`, `129f7ad8d5d`, `89f50dc5a6d` | OpenCL (Rusticl) and buffer-object cache work: overlapping kernel dispatches, cached host-readable buffers, staged reads of large write-combined textures, compute-blit leak fixes and a BO-cache cap at RAM/8, and a Rusticl BitFlags adaptation. `6da073a0d16` (partial unrolling of counted loops) changes the shared NIR/AGX compiler, so it reaches Vulkan shaders too; the validation below covers it |

The branch's own README (its landing page) describes these commit by
commit. `mesa-coopmat` builds the same commit, installed in its own
versioned prefix for compute. Until 26.3.0~devel^20261201gitf086df2-1 the package pinned the
earlier branch `reims-hk-roa` (`f086df291d13`, on `coopmat` 20e478a1ab11);
it is kept for reference.

Validated with a build of `574163f607d1` on an M1 Max: `vulkaninfo` reports
sample interlock, colour rasterization-order access and cooperative
matrices; dEQP-VK rasterization-order attachment access 96 pass, 184
unsupported, 0 fail; `fragment_shader_interlock` 192 pass, 384 unsupported,
0 fail; `cooperative_matrix` 540 pass, 0 fail, with no per-case difference
from a clean `coopmat-27` build; Reims' GPU suites pass, and a macOS guest
UI test passed with no multisample refusals and a complete login window.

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

The version is Mesa's `VERSION` at the pinned commit (27.0.0-devel), not
Fedora's `mesa-vulkan-drivers` (26.2.x for Fedora 44). The driver talks to
the kernel through the Asahi UAPI, which Mesa main and the fleet kernels
share; the build links the release's system libraries. To move it: update
`honeykrisp-plus` (rebase it on a newer Mesa main with the compute series),
test with macOS guests and the compute checks, then set `mesa_commit`, `mesa_tree`, `mesa_date`,
`mesa_version`, `mesa_base` and `Version` in the spec, `Release: 1`, and a
changelog entry (docs/maintainer-guide.md).
