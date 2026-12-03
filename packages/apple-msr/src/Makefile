# SPDX-License-Identifier: GPL-2.0-only
# Out-of-tree build for the Apple MSR scaler driver and msr-overlay against
# the running kernel (or KDIR).
KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build
PWD  := $(shell pwd)

all: modules

modules:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

.PHONY: all modules clean
