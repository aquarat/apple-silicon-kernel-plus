# Honeykrisp: a dma-buf import that cannot be bound fails (mesa-honeykrisp-plus)

| | |
|---|---|
| commit | github.com/aquarat/mesa branch `honeykrisp-plus`: `b5397fbf24b` (asahi: fail dma-buf imports instead of aborting; `6ca65ab0c5a` on `reims-guest` before); previously `patches/mesa/0003` of [aquarat/apple-macos-arm64-vm-guest](https://github.com/aquarat/apple-macos-arm64-vm-guest) (2026-11-15) |
| package | `mesa-honeykrisp-plus`, from 26.3.0~devel^20261201gitf086df2 (now 27.0.0~devel^20261201git574163f) |
| pull requests | the package switch in this repository (see the package changelog) |

## What it does

`agx_bo_import` no longer calls `abort()` when it cannot reserve a VMA for
an imported dma-buf or cannot bind it, and treats a zero or unaligned size
the same way: it frees what it set up for the new object, closes the
handle, and returns an error, which Vulkan reports as
`VK_ERROR_INVALID_EXTERNAL_HANDLE`. `DRM_IOCTL_ASAHI_VM_BIND` failures also
print `errno`.

## Why

Reims can import the guest's RAM as udmabufs (`GPU_UDMABUF=1`) to avoid a
copy each way. On kernels whose GEM shmem layer created imported dma-bufs
as plain shmem objects, a second import of the same chunk got `EALREADY`
from the bind, and Honeykrisp aborted, taking the GPU process and the
guest's GPU with it. With this change the import fails and Reims copies
that chunk instead.

## Testing

Tested by failing every import bind in userspace (an `LD_PRELOAD` shim):
no abort, Reims' Metal check stayed exact. In use on the macOS guest hosts
since 2026-11-15.

## Limitations, hardware, upstream

Error paths only. M1 and M2 GPUs. Not submitted to Mesa; this project's
work written with an AI coding agent from Mesa's source, MIT.
