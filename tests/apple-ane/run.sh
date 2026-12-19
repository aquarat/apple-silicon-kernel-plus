#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host tests of the apple-ane completion wait: the sleep plan, and the driver's
# own wait loop on a simulated engine. Needs a C compiler.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
driver=$here/../../packages/apple-ane/driver
out=$(mktemp -d)
trap 'rm -r "$out"' EXIT
sed -n '/^static int ane_tm_look(/,/^\/\* Upper bounds of the tm_wait_state/p' \
	"$driver/src/ane_tm.c" | sed '$d' > "$out/loop.inc"
for t in wait_test loop_test; do
	${CC:-cc} -std=gnu11 -O2 -Wall -Wextra -Wno-sign-compare \
		-I"$driver/include" -I"$out" -o "$out/$t" "$here/$t.c"
	"$out/$t"
done
