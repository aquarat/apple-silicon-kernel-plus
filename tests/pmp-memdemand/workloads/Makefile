# SPDX-License-Identifier: GPL-2.0-only
# Workloads of the PMP vote policy A/B (README.md next to this directory).
# -O3 without -mcpu=native: stream then matches the OpenMP reference STREAM
# on M1 (-O2 -mcpu=native is ~10 % slower). matvec needs FEAT_FHM (FMLAL).
CC ?= gcc
CFLAGS ?= -O3 -Wall -Wextra
MATVEC_ARCH ?= -march=armv8.2-a+fp16fml
LDLIBS = -pthread
PROGS = stream membursts migrate matvec pipebench chase

all: $(PROGS)

matvec: matvec.c
	$(CC) $(CFLAGS) $(MATVEC_ARCH) -pthread -o $@ $< $(LDLIBS)

%: %.c
	$(CC) $(CFLAGS) -pthread -o $@ $< $(LDLIBS)

clean:
	rm -f $(PROGS)

.PHONY: all clean
