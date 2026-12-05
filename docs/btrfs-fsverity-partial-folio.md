# btrfs: fs-verity verifies only the range that was read (backport)

| | |
|---|---|
| patch | `packages/kernel/patches/0040-btrfs-fix-the-fsverity-callback-where-unexpected-ran.patch` |
| subject | btrfs: fix the fsverity callback where unexpected range is verified |
| package | `kernel`, 7.3.4 `plus7` to `plus9`; **retired** in 7.3.7 `plus1` (Fedora's `patch-7.3-redhat.patch` has the fix) |
| upstream | mainline `254e15591ee4` (Qu Wenruo, reviewed by Eric Biggers), first in v7.4-rc2; not in 7.3.y up to 7.3.7 |
| pull requests | #35 |

## What it does

`btrfs_verify_folio()` is called when part of a folio has been read: one
block range of the folio, not necessarily all of it. It passed the whole
folio to `fsverity_verify_folio()`. The patch calls
`fsverity_verify_blocks()` with the range that was read instead, so blocks
of the same folio that are still being read are no longer hashed.

## Why

On 16K-page machines with fs-verity files on btrfs, running this kernel
or the stock Fedora Asahi kernels (7.1.13 too), the kernel log fills with
lines like

    fs-verity (nvme0n1p6, inode 26598006): FILE CORRUPTED! pos=0, level=-1,
      want_hash=sha256:..., real_hash=sha256:ad7facb2586fc6e966c004d7d1d16b024f5805ff7cb47c7a85dabd8b48892ca7

for many inodes, all with the same `real_hash`. That is the SHA-256 of a
4096-byte block of zeroes. The files are containerd's content-store blobs
(`/var/lib/containerd/io.containerd.content.v1.content/blobs/sha256/*`):
containerd (2.4 here) had turned fs-verity on for each blob, with 4K
Merkle blocks, and Docker reads image configs from there (`docker ps`, for
example). Six machines checked all had them, 2 to 879 lines a boot. Every
read still returned the correct data (the content matched the blob's
SHA-256 name).

Btrfs uses 4K blocks on these machines while a page is 16K (and since 7.2
btrfs also uses larger data folios), so a folio holds several blocks.
`btrfs_do_readpage()` walks the folio a block at a time: blocks with data
are queued in a bio that is submitted later, and blocks wholly past EOF are
zeroed and finished at once with `end_folio_read()`. That call verified the
whole folio, while the queued data blocks had not been read yet and were
still zero (Fedora enables `init_on_alloc`). The first such block failed,
fs-verity logged the zero hash at the folio's first block (`pos` is always
the start of the folio holding EOF), and the past-EOF range was left not
up to date. When the bio completed, the data blocks verified correctly; the
page cache then read the folio again, and this time the whole folio
verified. So the read succeeded, with a false corruption report and an
extra read of every such folio. Files whose size is a multiple of the folio
size never hit it.

Verifying the whole folio dates from btrfs's first fs-verity support
(`Fixes: 146054090b08`), but up to 6.19 `btrfs_verify_folio()` returned
early for a range starting at or past EOF, so this path did not reach it.
`b0160e4501bb` ("btrfs: consolidate fsverity_info lookup", Linux 7.0) moved
that EOF test to where the `fsverity_info` is looked up, once per folio or
bio, and the past-EOF call in `btrfs_do_readpage()` began verifying the
whole folio. 7.1 to 7.3 all have it. Upstream found the bug when large
data folios made it reachable with 4K pages too (the report has the same
zero-block `real_hash`).

## Design and alternatives

- **Backport the upstream fix unchanged** (chosen). It is one line, the
  7.3.4 function is identical to the one it patches, and it applies with an
  offset only.
- **Rate-limit or hide the message**: rejected. The report is the only
  sign of a real fs-verity failure; the bug is in what was verified, not in
  the reporting.
- **Put back the early return for ranges past EOF** (6.19 and earlier):
  would stop the EOF case only, not a folio whose blocks are read by
  several bios, which large folios make common.
- **Userspace** (containerd without fs-verity): the blobs that already
  have fs-verity keep it, and other fs-verity users would still hit the
  bug.

## Testing

A KVM guest (QEMU `virt`, `-cpu host`, M1 Ultra host) booted each kernel
with a small static `/init` (`tests/btrfs-fsverity-guest/`, with the
commands in `run-vm.sh`): a fresh btrfs (4K sectors, 16K nodes) on a
virtio disk, ten files of 5675 bytes to 8 MiB + 4K, fs-verity enabled (4K
Merkle blocks), page cache dropped, every file read back and compared,
three rounds; then the `FILE CORRUPTED` lines in the kernel log were
counted. A second test wrote a 12000-byte file with checksums off
(`nodatasum`, so only fs-verity can notice), changed one byte of its
second block in the disk image from the host, and read it back.

| kernel | reads correct (plain / `compress=zstd:1`) | `FILE CORRUPTED` lines (plain / zstd) | damaged block |
|---|---|---|---|
| 7.3.4 `plus5` (the released package) | 30/30 / 30/30 | 10 / 10, all with the zero-block hash | EIO; reported at `pos=4096` with the damaged block's hash, plus one false zero-block line at `pos=0` |
| 7.3.4 `plus7` (this patch, full RPM build) | 30/30 / 30/30 | 0 / 0 | EIO; reported at `pos=4096` with the damaged block's hash, nothing else |

fs-verity rate-limits its messages (10 per 5 s), so `plus5`'s 10 is a
lower bound; it logged for every file whose EOF folio has a block wholly
past EOF, and nothing for the 16K and 64K files. Reading only the first
block of the damaged file also fails with EIO on both kernels: the page
cache reads and verifies whole 16K folios, and the damaged block is in
the same folio.

## Limitations and open items

- Not booted on hardware yet: the test above ran the `plus7` kernel in a
  guest only.

## Hardware

Any machine; on Apple Silicon with Asahi's 16K pages it happens with every
fs-verity file whose size is not a multiple of 16K.

## Upstream status and provenance

Upstream (`254e15591ee4`, Qu Wenruo; reported by Roger Alasà,
<https://lore.kernel.org/linux-btrfs/CAELqY9==Ter2XQPRp=gjW5T75T+7kcZCXpn5roF2L6tY6mQNxw@mail.gmail.com/>).
The patch file is that commit with a note of its upstream id; drop it when
the pinned tree has it (Linux 7.4, or a 7.3.y stable release that picks it
up).

Dropped in 7.3.7 `plus1` ([kernel-7.3.7-rebase.md](kernel-7.3.7-rebase.md)):
kernel.org's 7.3.7 still lacks it, but Fedora backported the same change
into its own `patch-7.3-redhat.patch` from `kernel-7.3.6-0` on, which this
project's SRPM applies before its own patches, so 0040 no longer applied.
