/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Stock-4.14 SM-A225F ION UAPI ABI definitions.
 *
 * Matches ref/stock-4.14/drivers/staging/android/uapi/ion.h exactly for
 * native arm64 userspace callers (libion.so, libdmabufheap.so, libion_mtk.so).
 */

#ifndef _ION_UAPI_A22_H
#define _ION_UAPI_A22_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <linux/types.h>
#include <stddef.h>
#include <sys/ioctl.h>
#endif

enum ion_heap_type {
	ION_HEAP_TYPE_SYSTEM,
	ION_HEAP_TYPE_SYSTEM_CONTIG,
	ION_HEAP_TYPE_CARVEOUT,
	ION_HEAP_TYPE_CHUNK,
	ION_HEAP_TYPE_DMA,
	ION_HEAP_TYPE_CUSTOM2,
	ION_HEAP_TYPE_CUSTOM,
};

#define ION_HEAP_TYPE_RBIN		ION_HEAP_TYPE_CUSTOM2
#define ION_HEAP_RBIN_MASK		(1U << ION_HEAP_TYPE_RBIN)
#define ION_NUM_HEAP_IDS		(sizeof(unsigned int) * 8)

#define ION_FLAG_CACHED			1U
#define ION_FLAG_CACHED_NEEDS_SYNC	2U
#define ION_FLAG_FREE_WITHOUT_DEFER	4U

struct ion_allocation_data {
	size_t len;
	size_t align;
	unsigned int heap_id_mask;
	unsigned int flags;
	int handle;
};

struct ion_fd_data {
	int handle;
	int fd;
};

struct ion_handle_data {
	int handle;
};

struct ion_custom_data {
	unsigned int cmd;
	unsigned long arg;
};

#define MAX_HEAP_NAME			32

struct ion_heap_data {
	char name[MAX_HEAP_NAME];
	__u32 type;
	__u32 heap_id;
	__u32 reserved0;
	__u32 reserved1;
	__u32 reserved2;
};

struct ion_heap_query {
	__u32 cnt;
	__u32 reserved0;
	__u64 heaps;
	__u32 reserved1;
	__u32 reserved2;
};

#define ION_IOC_MAGIC		'I'

#define ION_IOC_ALLOC		_IOWR(ION_IOC_MAGIC, 0, \
				      struct ion_allocation_data)
#define ION_IOC_FREE		_IOWR(ION_IOC_MAGIC, 1, \
				      struct ion_handle_data)
#define ION_IOC_MAP		_IOWR(ION_IOC_MAGIC, 2, \
				      struct ion_fd_data)
#define ION_IOC_SHARE		_IOWR(ION_IOC_MAGIC, 4, \
				      struct ion_fd_data)
#define ION_IOC_IMPORT		_IOWR(ION_IOC_MAGIC, 5, \
				      struct ion_fd_data)
#define ION_IOC_CUSTOM		_IOWR(ION_IOC_MAGIC, 6, \
				      struct ion_custom_data)
#define ION_IOC_SYNC		_IOWR(ION_IOC_MAGIC, 7, \
				      struct ion_fd_data)
#define ION_IOC_HEAP_QUERY	_IOWR(ION_IOC_MAGIC, 8, \
				      struct ion_heap_query)

#endif /* _ION_UAPI_A22_H */
