# Out-of-tree shim modules for SM-A225F (mt6768) on linux-mt6768.
# Usage:
#   make                        # build all enabled shims in Kbuild
#   make W=1                    # Gate 1 strict build
#   make SUBSYS=ion W=1         # build a single shim subdir (swarm workers)
#   make clean
KDIR ?= $(abspath $(CURDIR)/../..)
ARCH ?= arm64
LLVM ?= 1

ifdef SUBSYS
CORE_SYMVERS := $(CURDIR)/core/Module.symvers
ifneq ($(SUBSYS),core)
EXTRA_SYMS := KBUILD_EXTRA_SYMBOLS=$(CORE_SYMVERS)
endif
all modules:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CURDIR)/$(SUBSYS) \
		$(EXTRA_SYMS) KCFLAGS="-I$(CURDIR)/include" modules

clean:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CURDIR)/$(SUBSYS) clean
else
all modules:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) LLVM=$(LLVM) M=$(CURDIR) clean
endif

.PHONY: all modules clean
