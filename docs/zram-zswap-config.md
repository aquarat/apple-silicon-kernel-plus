# zram and zswap config: access times, block state, zstd for zswap

| | |
|---|---|
| files | `packages/kernel/configs/plus-aarch64.config` (no patch) |
| options | `CONFIG_ZRAM_TRACK_ENTRY_ACTIME=y`, `CONFIG_ZRAM_MEMORY_TRACKING=y`, `CONFIG_CRYPTO_ZSTD=y`, `CONFIG_ZSWAP_COMPRESSOR_DEFAULT_ZSTD=y` (with `# CONFIG_ZSWAP_COMPRESSOR_DEFAULT_LZO is not set`) |
| package | `kernel`, from 7.3.4 `plus8` |
| was | Fedora's choices: all off, `CRYPTO_ZSTD=m`, zswap default `lzo` |

## What it does

- **`ZRAM_TRACK_ENTRY_ACTIME`**: zram keeps the last access time of each
  stored page. `echo <seconds> > /sys/block/zramN/idle` then marks only the
  pages not touched for that long as idle, so `writeback idle` (to a
  backing device) and `recompress type=idle` act on pages that are really
  cold. Without it the file accepts only `all`, which marks every stored
  page idle, recently used or not.
- **`ZRAM_MEMORY_TRACKING`**: `/sys/kernel/debug/zram/zramN/block_state`,
  one line per stored page with its access time and flags (same-filled,
  written back, huge, idle, recompressed, incompressible). It shows how
  old and how compressible a zram device's contents are. It depends on
  `DEBUG_FS` (Fedora has it on) and selects `ZRAM_TRACK_ENTRY_ACTIME`.
- **`ZSWAP_COMPRESSOR_DEFAULT_ZSTD`**: zswap uses zstd unless
  `zswap.compressor=` says otherwise. zswap is still off by default
  (`ZSWAP_DEFAULT_ON` is Fedora's `n`); this only changes the compressor a
  machine that turns zswap on gets without also passing
  `zswap.compressor=zstd`. The choice selects `CRYPTO_ZSTD`, which so becomes
  built in (`y`) instead of a module; the config says so explicitly, or
  Fedora's config check would see `m` turn into `y`.

Fedora's debug kernels (`kernel-aarch64-16k-debug-fedora.config`) already
set both zram options; the non-debug configs did not.

## Why

Anonymous memory that is reclaimed goes to compressed swap in RAM: zram
(Fedora's default, via zram-generator) or zswap in front of a swap file.
How much RAM that saves depends on the compressor; how well the swapped
data can be aged decides whether writeback or recompression can be aimed
at the right pages.

Ratios of resident anonymous memory of real services and of model weights,
on a machine with 16K pages: each page compressed on its own (userspace
codecs) and charged the way zram and zsmalloc store it:

| data | lzo-rle (lzo1x-1) | zstd level 1 | zstd level 3 |
|---|---|---|---|
| Python heap | 3.11 | 4.86 | 4.97 |
| Node heap | 3.11 | 4.72 | 4.67 |
| JVM heap | 2.01 | 2.67 | 2.73 |
| GGUF/ONNX model weights | 1.00 | 1.00 | 1.00 |

- zstd stores heap pages in 1.36-1.6 times less RAM than lzo-rle (the
  kernel's crypto zstd, which zswap uses, is level 3).
- Bringing a page back costs about the same: about 13 µs per 16K page for
  both (single-core decompression of 1.0-1.4 GB/s for zstd, 1.3-1.6 GB/s
  for lzo). Compressing costs more with zstd (about 40 µs a page against
  about 20-25 µs for lzo), but that happens at reclaim, not when a program
  waits for its page.
- Model weights do not compress with any of them, so for them only
  writeback (zram) or zswap's writeback to the swap file frees RAM.
- The lzo column is userspace lzo1x-1. On running machines zram with the
  kernel's lzo-rle stored 2.82x and 2.31x, and zram with zstd 4.4x for the
  compressible part, consistent with the table.

`idle <seconds>` matters for the incompressible case: a zram device full
of weights that are never touched can write exactly those pages to a
backing device, instead of every page or none.

### Cost

On 64-bit kernels the access time costs no memory in this tree: each zram
slot is 16 bytes either way, because the 32-bit access time shares the
8-byte word that holds the slot's flags and its lock
(`struct zram_table_entry` in `drivers/block/zram/zram_drv.h`). An earlier
estimate of about 4 MiB per 8 GiB zram device (8 bytes per 16K slot)
assumed a separate field. The remaining cost is reading the boot-time
clock when a slot is written or read. `ZRAM_MEMORY_TRACKING` adds one
debugfs directory per device.

## Design and alternatives

- **Change the zswap default in the kernel** (chosen): a machine that turns
  zswap on gets zstd without extra command line options.
- **`zswap.compressor=zstd` per machine**: works on any kernel and is still
  the way on stock kernels, but every machine has to carry it.
- **Change zram's default too (`ZRAM_DEF_COMP_ZSTD`)**: not done here.
  zram-generator sets the algorithm per device (`compression-algorithm` in
  `zram-generator.conf`), which is where machines already choose it.
- **`ZSMALLOC_CHAIN_SIZE=16`**: would let pages that compress to a bit
  less than 16K still be stored compressed (the raw threshold moves from
  14,553 to 15,385 bytes on 16K pages). Not done without a measurement.

## Testing

`PREP_CHECK=1 scripts/make-srpm.sh kernel` in the `askp-tools:44`
container: the patches apply and Fedora's config checks pass, so
`olddefconfig` keeps all four options in the 16k and 16k-debug configs
(Fedora's check fails on any value it changes). As a control, the same
check with `CRYPTO_ZSTD=m` failed for every aarch64 config with `Found
CONFIG_CRYPTO_ZSTD=y after generation`: the zstd choice is taken and
pulls zstd in. The options were checked
against the Kconfig files of the pinned Asahi tree (`201be96df565`);
Fedora's patch does not touch them.

## Limitations and open items

- Not booted yet.
- The ratios come from service heaps captured on one set of machines;
  other workloads compress differently.

## Hardware

Any; the measurements are from Apple silicon machines with 16K pages.

## Upstream status

Kernel configuration only; all four options are upstream Kconfig symbols.
