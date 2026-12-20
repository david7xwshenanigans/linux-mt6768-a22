# SPDX-License-Identifier: GPL-2.0
KDIR ?= /home/zears/android/kernel/linux-mt6768
ARCH ?= arm64
LLVM ?= 1
M ?= $(CURDIR)

.PHONY: all modules clean test

all: modules

modules:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(M) modules

clean:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(M) clean

test:
	$(MAKE) -C tests
