# SPDX-License-Identifier: GPL-2.0
# Top-level Makefile for MT6768 CONNAC1x Wi-Fi out-of-tree modules on Linux 7.4

KERNEL_SRC ?= /home/zears/android/kernel/linux-mt6768
ARCH ?= arm64
LLVM ?= 1
COMMON_SYMVERS ?= $(abspath $(CURDIR)/../common/Module.symvers)
ADAPTOR_DIR := $(CURDIR)/adaptor
CORE_DIR := $(CURDIR)/core

.PHONY: all adaptor core tests clean

all: adaptor core tests

adaptor:
	$(MAKE) -C $(KERNEL_SRC) ARCH=$(ARCH) LLVM=$(LLVM) M=$(ADAPTOR_DIR) \
		KBUILD_EXTRA_SYMBOLS="$(COMMON_SYMVERS)" modules

core: adaptor
	$(MAKE) -C $(KERNEL_SRC) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CORE_DIR) \
		KBUILD_EXTRA_SYMBOLS="$(COMMON_SYMVERS) $(ADAPTOR_DIR)/Module.symvers" modules

tests:
	$(MAKE) -C tests

clean:
	$(MAKE) -C $(KERNEL_SRC) ARCH=$(ARCH) LLVM=$(LLVM) M=$(ADAPTOR_DIR) clean
	$(MAKE) -C $(KERNEL_SRC) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CORE_DIR) clean
	$(MAKE) -C tests clean
