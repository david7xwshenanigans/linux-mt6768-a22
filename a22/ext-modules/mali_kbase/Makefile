# SPDX-License-Identifier: GPL-2.0
# Out-of-tree Makefile for MT6768 Mali-G52 mali_kbase.ko (Linux 7.4-rc6).
# NOTE: Unbind or blacklist panfrost at runtime before loading mali_kbase.ko.

KDIR ?= /home/zears/android/kernel/linux-mt6768
ARCH ?= arm64
LLVM ?= 1
MDIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

.PHONY: all clean

all:
	$(MAKE) -C $(KDIR) M=$(MDIR) ARCH=$(ARCH) LLVM=$(LLVM) modules

clean:
	$(MAKE) -C $(KDIR) M=$(MDIR) ARCH=$(ARCH) LLVM=$(LLVM) clean
