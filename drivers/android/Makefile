# SPDX-License-Identifier: GPL-2.0-only
ccflags-y += -I$(src)			# needed for trace events

obj-$(CONFIG_ANDROID_BINDERFS)		+= binderfs.o
obj-$(CONFIG_ANDROID_BINDER_IPC)	+= binder.o binder_alloc.o binder_netlink.o
obj-$(CONFIG_ANDROID_BINDER_IPC_RUST)	+= binder/
obj-$(CONFIG_WMK_PATCH_ION_SHIM)	+= ion_shim.o
obj-$(CONFIG_WMK_PATCH_MTK_DISP_SHIM)	+= mtk_disp_shim.o
obj-$(CONFIG_WMK_PATCH_ASHMEM_SHIM)	+= ashmem_shim.o
