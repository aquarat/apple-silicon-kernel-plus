# SPDX-License-Identifier: GPL-2.0-only
# Static, so that the binaries run on any of the lab machine's kernels.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra

all: amx-ctx-test amx-kvm-test

amx-ctx-test: amx-ctx-test.c
	$(CC) $(CFLAGS) -static -pthread -o $@ $<

amx-kvm-test: amx-kvm-test.c
	$(CC) $(CFLAGS) -static -o $@ $<

clean:
	rm -f amx-ctx-test amx-kvm-test

.PHONY: all clean
