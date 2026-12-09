#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Create the COPR project (or update its description) and its package
# definitions (by the owner).
#
#   scripts/copr-setup.sh [OWNER/PROJECT]     default: aquarat/apple-silicon-kernel-plus
#   DRY_RUN=1 scripts/copr-setup.sh           print the commands only
#
# Needs copr-cli with a valid ~/.config/copr (https://copr.fedorainfracloud.org/api/).
# Re-running is safe: existing packages are edited, not duplicated.
#
# Every package is an SCM package built with the make_srpm method: COPR clones
# this repository and runs `.copr/Makefile srpm`, which calls
# scripts/make-srpm.sh. That step has network access (downloads, cargo
# vendor); the RPM builds themselves do not need it.
set -euo pipefail
PROJECT=${1:-aquarat/apple-silicon-kernel-plus}
CLONE_URL=${CLONE_URL:-https://github.com/aquarat/apple-silicon-kernel-plus.git}
BRANCH=${BRANCH:-main}
CHROOTS=(fedora-44-aarch64)
run() { echo "+ $*"; [ "${DRY_RUN:-0}" = 1 ] || "$@"; }

# package -> the "spec" path the Makefile derives the package from
declare -A SPEC=(
    [kernel]=packages/kernel/kernel.spec
    [apple-avd]=packages/apple-avd/apple-avd.spec
    [apple-ave]=packages/apple-ave/apple-ave.spec
    [apple-silicon-thunderbolt]=packages/apple-silicon-thunderbolt/apple-silicon-thunderbolt.spec
    [mesa-honeykrisp-plus]=packages/mesa-honeykrisp-plus/mesa-honeykrisp-plus.spec
    [mesa-coopmat]=packages/mesa-coopmat/mesa-coopmat.spec
    [qemu-vmapple]=packages/qemu-vmapple/qemu-vmapple.spec
    [reims-vgpu-backend]=packages/reims-vgpu-backend/reims-vgpu-backend.spec
    [apple-pmp-enable]=packages/apple-pmp-enable/apple-pmp-enable.spec
    [apple-msr]=packages/apple-msr/apple-msr.spec
    [apple-ane]=packages/apple-ane/apple-ane.spec
    [astop]=astop/astop.spec
)
# qemu-vmapple contains no Reims code; Reims is the separate program
# reims-vgpu-backend (LICENSING.md, qemu-vmapple and reims-vgpu-backend).

# Packages built from another repository (default: CLONE_URL, this one).
# astop is in apple-silicon-kernel-plus-utilities, which has its own
# .copr/Makefile; scripts/copr-sync.py and the copr-build workflow only
# track packages/ here, so astop builds are started by hand:
#   copr-cli build-package aquarat/apple-silicon-kernel-plus --name astop
declare -A CLONE=(
    [astop]=https://github.com/aquarat/apple-silicon-kernel-plus-utilities.git
)

# Build timeouts in seconds (COPR's default is 5 hours).
declare -A TIMEOUT=([kernel]=72000 [qemu-vmapple]=36000 [reims-vgpu-backend]=36000
                    [mesa-honeykrisp-plus]=18000 [mesa-coopmat]=18000 [apple-avd]=3600 [apple-ave]=3600
                    [apple-silicon-thunderbolt]=3600 [apple-pmp-enable]=3600 [apple-msr]=3600 [apple-ane]=3600
                    [astop]=3600)

# Appended to the project description: the licences, and the trademarks it names.
LICENCE_NOTE="Licences: the kernel and the AVD/AVE drivers GPL-2.0-only (the AVD driver also MIT and BSD-2-Clause files); Mesa MIT; QEMU GPL-2.0-only with GPL-2.0-compatible files; Reims LGPL-3.0-or-later and GPL-2.0-or-later with permissively licensed Rust crates; this project's scripts and astop GPL-2.0-only. Details: https://github.com/aquarat/apple-silicon-kernel-plus/blob/main/LICENSING.md. No Apple firmware or macOS software is included. Fedora is a trademark of Red Hat, Inc.; Apple, Mac and Metal are trademarks of Apple Inc."

DESCRIPTION="Unofficial packages for Fedora Asahi Remix: an experimental kernel from the Asahi Linux kernel tree (a newer Linux than @asahi's, with Thunderbolt/USB4) with KVM patches for macOS guests, AVD/AVE video drivers and the MSR scaler (DKMS), a patched Honeykrisp Vulkan driver, an opt-in Honeykrisp build with cooperative matrices for GPU compute, QEMU with vmapple plus the Reims paravirtual GPU as a separate process, and astop, a terminal dashboard for CPU, GPU, Neural Engine, power and memory use. Not affiliated with or endorsed by Asahi Linux, Fedora or Apple. $LICENCE_NOTE"

INSTRUCTIONS="See https://github.com/aquarat/apple-silicon-kernel-plus#install. Enabling this repository replaces the stock @asahi kernel with this project's experimental kernel build; read the README's Rollback section first. Do not report bugs from these packages to Asahi Linux or Fedora."

name=${PROJECT#*/}
if ! copr-cli get "$PROJECT" >/dev/null 2>&1; then
    chroot_args=()
    for c in "${CHROOTS[@]}"; do chroot_args+=(--chroot "$c"); done
    run copr-cli create "$name" "${chroot_args[@]}" \
        --description "$DESCRIPTION" \
        --instructions "$INSTRUCTIONS" \
        --enable-net off --unlisted-on-hp off --appstream off
else
    # Keep the description and instructions current on an existing project.
    run copr-cli modify "$PROJECT" --description "$DESCRIPTION" --instructions "$INSTRUCTIONS"
fi

for p in "${!SPEC[@]}"; do
    args=(--name "$p" --clone-url "${CLONE[$p]:-$CLONE_URL}" --commit "$BRANCH"
          --spec "${SPEC[$p]}" --method make_srpm --webhook-rebuild off
          --timeout "${TIMEOUT[$p]}")
    if copr-cli get-package "$PROJECT" --name "$p" >/dev/null 2>&1; then
        run copr-cli edit-package-scm "$PROJECT" "${args[@]}"
    else
        run copr-cli add-package-scm "$PROJECT" "${args[@]}"
    fi
done
echo "done: builds are started by .github/workflows (or: copr-cli build-package $PROJECT --name <package>)"
