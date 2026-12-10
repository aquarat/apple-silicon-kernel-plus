# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(KERNELRELEASE),)
obj-m := ane.o
ane-y := src/ane_drv.o src/ane_tm.o src/ane_perf.o ane_stats_show.o
ccflags-y += -DANE_MODULE_VERSION='"0.5.14.8"' -I$(src)/include
else
KDIR ?= /lib/modules/$(shell uname -r)/build
all:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules
clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean
.PHONY: all clean
endif
