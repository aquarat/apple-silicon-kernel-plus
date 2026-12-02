# SPDX-License-Identifier: GPL-2.0-only
# Workloads of the PMP vote policy A/B (README.md next to this directory).
CC ?= gcc
CFLAGS ?= -O2 -mcpu=native -Wall -Wextra
LDLIBS = -pthread
PROGS = stream membursts migrate matvec pipebench

all: $(PROGS)

%: %.c
	$(CC) $(CFLAGS) -pthread -o $@ $< $(LDLIBS)

clean:
	rm -f $(PROGS)

.PHONY: all clean
