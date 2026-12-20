KERNEL_SRC ?= $(abspath $(CURDIR)/../../../..)
M ?= $(CURDIR)
ARCH ?= arm64
LLVM ?= 1

modules modules_install clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) ARCH=$(ARCH) LLVM=$(LLVM) $(KBUILD_OPTIONS) KBUILD_EXTRA_SYMBOLS="$(EXTRA_SYMBOLS)" $(@)
