# SPDX-License-Identifier: GPL-2.0-only
# Static, so that the binary runs on any of the lab machine's kernels.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra

amx-ctx-test: amx-ctx-test.c
	$(CC) $(CFLAGS) -static -pthread -o $@ $<

clean:
	rm -f amx-ctx-test

.PHONY: clean
