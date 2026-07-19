# SPDX-License-Identifier: GPL-2.0
# Out-of-tree Makefile for bitscore.ko (core.o + stats.o) and bitsfeed.ko

obj-m += bitscore.o
bitscore-objs := core.o stats.o

obj-m += bitsfeed.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	$(MAKE) -C $(KDIR) M=$(PWD) INSTALL_MOD_DIR=extra modules_install

.PHONY: all clean install
