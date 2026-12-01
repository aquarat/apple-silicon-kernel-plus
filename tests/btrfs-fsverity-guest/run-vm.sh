#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Boot a kernel in a throwaway KVM guest with the btrfs fs-verity test /init
# (docs/btrfs-fsverity-partial-folio.md). Needs a 16K-page arm64 host with
# KVM, qemu-system-aarch64, gcc with a static libc, cpio and mkfs.btrfs.
#
#   run-vm.sh <workdir> <kernel Image> <label> <mode> [mountopts] [--newimg]
#
# <workdir> holds init.c (copy it there) and gets initramfs.cpio, disk.img
# and <label>.log. The kernel must be a raw Image: unzboot.py makes one from
# a Fedora vmlinuz (QEMU cannot unpack zstd zboot images).
# mode: ab | corrupt-prep | corrupt-read. The negative control:
#   run-vm.sh W Image neg-prep corrupt-prep nodatasum --newimg
#   python3 damage.py W/disk.img
#   run-vm.sh W Image neg-read corrupt-read
set -euo pipefail
W=$1; K=$2; L=$3; MODE=$4; OPTS=${5:-}; NEW=${6:-}
cd "$W"
if [ ! -f initramfs.cpio ] || [ init.c -nt initramfs.cpio ]; then
    gcc -O2 -static -o init init.c
    rm -rf root && mkdir -p root/dev root/proc root/mnt
    cp init root/init
    (cd root && find . | cpio -o -H newc --quiet) > initramfs.cpio
fi
if [ "$NEW" = --newimg ] || [ ! -f disk.img ]; then
    truncate -s 0 disk.img
    truncate -s 1G disk.img
    mkfs.btrfs -q -f -s 4096 -n 16384 disk.img
fi
append="console=ttyAMA0 rdinit=/init panic=-1 quiet loglevel=4 vt.mode=$MODE"
[ -n "$OPTS" ] && append="$append vt.mountopts=$OPTS"
timeout 300 qemu-system-aarch64 -M virt,gic-version=3,highmem=off -accel kvm -cpu host \
    -smp 2 -m 2048 -nographic -no-reboot -nodefaults -serial stdio \
    -kernel "$K" -initrd initramfs.cpio -append "$append" \
    -drive file=disk.img,if=virtio,format=raw > "$L.log" 2>&1 || echo "qemu exit $?"
grep -a 'RESULT\|FILE CORRUPTED\|Kernel panic\|BUG\|WARNING' "$L.log" | cut -c1-260
