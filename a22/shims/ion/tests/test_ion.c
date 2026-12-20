// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_ion.ko (/dev/ion).
 *
 * Tests:
 *   1. /dev/ion open + /sys/kernel/mtk_shim/subsystems registration
 *   2. ION_IOC_HEAP_QUERY count, heap metadata, zero-cnt and reserved checks
 *   3. ION_IOC_ALLOC (cached & uncached), ION_IOC_SHARE, ION_IOC_MAP,
 *      mmap read/write integrity, ION_IOC_SYNC, ION_IOC_FREE
 *   4. ION_IOC_IMPORT same-client refcount dedup and cross-client import
 *   5. Handle lifecycle cleanup on close() (no leaks/oops on reopen/stress)
 *   6. Invalid handle, zero len, overflow len, bad flags, bad align,
 *      bad heap mask, ENOTTY, EBADF, EFAULT
 *   7. ION_IOC_CUSTOM + unknown 0x80044909 fallthrough logged in
 *      /sys/kernel/mtk_shim/traps
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../ion_uapi_a22.h"

#define ION_DEV		"/dev/ion"
#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"
#define ION_UNKNOWN_NR9	_IOR(ION_IOC_MAGIC, 9, unsigned int)

static int g_pass;
static int g_fail;

static void check(int cond, const char *name)
{
	if (cond) {
		g_pass++;
		printf("  [PASS] %s\n", name);
	} else {
		g_fail++;
		printf("  [FAIL] %s (errno=%d: %s)\n",
		       name, errno, strerror(errno));
	}
}

static int read_file(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

static int write_file(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, val, strlen(val));
	close(fd);
	return n == (ssize_t)strlen(val) ? 0 : -1;
}

static void test_heap_query(int ion_fd)
{
	struct ion_heap_query q;
	struct ion_heap_data heaps[4];
	int rc;

	printf("\n=== [1] ION_IOC_HEAP_QUERY ===\n");
	memset(&q, 0, sizeof(q));
	rc = ioctl(ion_fd, ION_IOC_HEAP_QUERY, &q);
	check(rc == 0 && q.cnt >= 1, "query heap count >= 1");

	memset(heaps, 0, sizeof(heaps));
	q.heaps = (uintptr_t)heaps;
	q.cnt = 4;
	rc = ioctl(ion_fd, ION_IOC_HEAP_QUERY, &q);
	check(rc == 0 && q.cnt >= 1, "query heap descriptors");
	check(heaps[0].type == ION_HEAP_TYPE_SYSTEM &&
	      heaps[0].name[0] != '\0',
	      "heap 0 is system heap with non-empty name");

	memset(&q, 0, sizeof(q));
	q.heaps = (uintptr_t)heaps;
	q.cnt = 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_HEAP_QUERY, &q) == -1 && errno == EINVAL,
	      "heap query with non-NULL buffer and cnt=0 returns EINVAL");

	memset(&q, 0, sizeof(q));
	q.reserved0 = 1;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_HEAP_QUERY, &q) == -1 && errno == EINVAL,
	      "heap query with non-zero reserved0 returns EINVAL");

	memset(&q, 0, sizeof(q));
	q.heaps = 0x1000UL;
	q.cnt = 1;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_HEAP_QUERY, &q) == -1 && errno == EFAULT,
	      "heap query with bad heaps pointer returns EFAULT");
}

static void test_alloc_share_map_sync_free(int ion_fd)
{
	struct ion_allocation_data alloc;
	struct ion_fd_data fdd;
	struct ion_handle_data hd;
	unsigned char *map1, *map2;
	int share_fd = -1;
	int map_fd = -1;
	int rc;

	printf("\n=== [2] alloc/share/map/mmap/sync/free ===\n");
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 8192;
	alloc.align = 4096;
	alloc.heap_id_mask = 1U << 0;
	alloc.flags = ION_FLAG_CACHED;
	rc = ioctl(ion_fd, ION_IOC_ALLOC, &alloc);
	check(rc == 0 && alloc.handle > 0, "ION_IOC_ALLOC cached 8 KiB");
	if (rc != 0)
		return;

	memset(&fdd, 0, sizeof(fdd));
	fdd.handle = alloc.handle;
	rc = ioctl(ion_fd, ION_IOC_SHARE, &fdd);
	check(rc == 0 && fdd.fd >= 0, "ION_IOC_SHARE returns valid fd");
	share_fd = fdd.fd;

	memset(&fdd, 0, sizeof(fdd));
	fdd.handle = alloc.handle;
	rc = ioctl(ion_fd, ION_IOC_MAP, &fdd);
	check(rc == 0 && fdd.fd >= 0, "ION_IOC_MAP returns valid fd");
	map_fd = fdd.fd;

	map1 = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, map_fd, 0);
	check(map1 != MAP_FAILED, "mmap map_fd succeeded");
	if (map1 != MAP_FAILED) {
		int zeroed = 1;

		for (size_t i = 0; i < 8192; i++) {
			if (map1[i] != 0) {
				zeroed = 0;
				break;
			}
		}
		check(zeroed, "allocated buffer is zero-initialized");
		memset(map1, 0x5a, 4096);
		memset(map1 + 4096, 0xa5, 4096);
	}

	memset(&fdd, 0, sizeof(fdd));
	fdd.fd = share_fd;
	check(ioctl(ion_fd, ION_IOC_SYNC, &fdd) == 0,
	      "ION_IOC_SYNC on share_fd succeeds");

	map2 = mmap(NULL, 4096, PROT_READ, MAP_SHARED, share_fd, 4096);
	check(map2 != MAP_FAILED, "mmap share_fd with offset 4096 succeeded");
	if (map2 != MAP_FAILED) {
		check(map2[0] == 0xa5 && map2[4095] == 0xa5,
		      "shared mapping reflects written data across offset");
		munmap(map2, 4096);
	}

	if (map1 != MAP_FAILED)
		munmap(map1, 8192);

	/* Free handle while dmabuf fds remain valid, then close fds. */
	memset(&hd, 0, sizeof(hd));
	hd.handle = alloc.handle;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == 0, "ION_IOC_FREE succeeds");

	errno = 0;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == -1 && errno == EINVAL,
	      "double ION_IOC_FREE returns EINVAL");

	close(map_fd);
	close(share_fd);

	/* Uncached (writecombine) allocation path. */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 4096;
	alloc.align = 0;
	alloc.heap_id_mask = 1U << 0;
	alloc.flags = 0;
	rc = ioctl(ion_fd, ION_IOC_ALLOC, &alloc);
	check(rc == 0 && alloc.handle > 0, "ION_IOC_ALLOC uncached 4 KiB");
	if (rc == 0) {
		memset(&fdd, 0, sizeof(fdd));
		fdd.handle = alloc.handle;
		if (ioctl(ion_fd, ION_IOC_MAP, &fdd) == 0) {
			map1 = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
				    MAP_SHARED, fdd.fd, 0);
			check(map1 != MAP_FAILED, "mmap uncached buffer");
			if (map1 != MAP_FAILED) {
				map1[0] = 0x33;
				check(map1[0] == 0x33, "uncached write/read");
				munmap(map1, 4096);
			}
			close(fdd.fd);
		}
		hd.handle = alloc.handle;
		check(ioctl(ion_fd, ION_IOC_FREE, &hd) == 0,
		      "free uncached buffer");
	}
}

static void test_import_and_lifecycle(int ion_fd)
{
	struct ion_allocation_data alloc;
	struct ion_fd_data fdd;
	struct ion_handle_data hd;
	int ion_fd2;
	int share_fd;
	int h1, h2;

	printf("\n=== [3] ION_IOC_IMPORT & close() lifecycle ===\n");
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 4096;
	alloc.heap_id_mask = 1U << 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == 0, "alloc for import");
	h1 = alloc.handle;

	memset(&fdd, 0, sizeof(fdd));
	fdd.handle = h1;
	check(ioctl(ion_fd, ION_IOC_SHARE, &fdd) == 0, "share for import");
	share_fd = fdd.fd;

	/* Same client import returns same handle and bumps refcnt. */
	memset(&fdd, 0, sizeof(fdd));
	fdd.fd = share_fd;
	check(ioctl(ion_fd, ION_IOC_IMPORT, &fdd) == 0 && fdd.handle == h1,
	      "same-client import deduplicates handle");

	/* Cross-client import gives independent handle. */
	ion_fd2 = open(ION_DEV, O_RDWR);
	check(ion_fd2 >= 0, "open second /dev/ion client");
	if (ion_fd2 >= 0) {
		memset(&fdd, 0, sizeof(fdd));
		fdd.fd = share_fd;
		check(ioctl(ion_fd2, ION_IOC_IMPORT, &fdd) == 0 &&
		      fdd.handle > 0,
		      "cross-client ION_IOC_IMPORT succeeds");
		h2 = fdd.handle;
		/* Close client2 without freeing h2 to test release cleanup. */
		(void)h2;
		close(ion_fd2);
	}

	/* First free drops refcnt from 2->1, second free drops 1->0. */
	hd.handle = h1;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == 0,
	      "first free after same-client import");
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == 0,
	      "second free releases handle");
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == -1 && errno == EINVAL,
	      "third free returns EINVAL");

	close(share_fd);

	/* Leak-on-close test across multiple handles. */
	ion_fd2 = open(ION_DEV, O_RDWR);
	check(ion_fd2 >= 0, "open client for close-cleanup test");
	if (ion_fd2 >= 0) {
		int ok = 1;

		for (int i = 0; i < 8; i++) {
			memset(&alloc, 0, sizeof(alloc));
			alloc.len = 4096;
			alloc.heap_id_mask = 1U << 0;
			if (ioctl(ion_fd2, ION_IOC_ALLOC, &alloc) != 0)
				ok = 0;
		}
		check(ok, "allocated 8 unfreed handles on transient client");
		close(ion_fd2);
	}
}

static void test_errors_and_traps(int ion_fd)
{
	struct ion_allocation_data alloc;
	struct ion_handle_data hd;
	struct ion_fd_data fdd;
	struct ion_custom_data custom;
	char buf[8192];
	char needle[128];

	printf("\n=== [4] Error paths & /sys/kernel/mtk_shim/traps ===\n");

	/* Zero len */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 0;
	alloc.heap_id_mask = 1U << 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == EINVAL,
	      "alloc len=0 returns EINVAL");

	/* Overflow len */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = (size_t)-1;
	alloc.heap_id_mask = 1U << 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == EINVAL,
	      "alloc len=SIZE_MAX returns EINVAL");

	/* Bad flags */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 4096;
	alloc.heap_id_mask = 1U << 0;
	alloc.flags = 0x8000U;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == EINVAL,
	      "alloc bad flags returns EINVAL");

	/* Non-power-of-2 align */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 4096;
	alloc.align = 3000;
	alloc.heap_id_mask = 1U << 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == EINVAL,
	      "alloc non-pow2 align returns EINVAL");

	/* Zero / unknown heap mask */
	memset(&alloc, 0, sizeof(alloc));
	alloc.len = 4096;
	alloc.heap_id_mask = 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == EINVAL,
	      "alloc heap_id_mask=0 returns EINVAL");

	alloc.heap_id_mask = 1U << 31;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, &alloc) == -1 && errno == ENODEV,
	      "alloc unknown heap_id_mask returns ENODEV");

	/* Invalid handles */
	hd.handle = 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == -1 && errno == EINVAL,
	      "free handle=0 returns EINVAL");

	hd.handle = 99999;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_FREE, &hd) == -1 && errno == EINVAL,
	      "free unknown handle returns EINVAL");

	memset(&fdd, 0, sizeof(fdd));
	fdd.handle = -5;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_SHARE, &fdd) == -1 && errno == EINVAL,
	      "share negative handle returns EINVAL");

	/* Bad fd on import / sync / ioctl */
	memset(&fdd, 0, sizeof(fdd));
	fdd.fd = -1;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_IMPORT, &fdd) == -1 && errno == EBADF,
	      "import fd=-1 returns EBADF");

	errno = 0;
	check(ioctl(ion_fd, ION_IOC_SYNC, &fdd) == -1 && errno == EBADF,
	      "sync fd=-1 returns EBADF");

	errno = 0;
	check(ioctl(-1, ION_IOC_HEAP_QUERY, &alloc) == -1 && errno == EBADF,
	      "ioctl on fd=-1 returns EBADF");

	/* EFAULT on bad user pointers */
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_ALLOC, (unsigned long)0xdeadUL) == -1 &&
	      errno == EFAULT,
	      "alloc bad pointer returns EFAULT");

	errno = 0;
	check(ioctl(ion_fd, ION_IOC_FREE, (unsigned long)0xdeadUL) == -1 &&
	      errno == EFAULT,
	      "free bad pointer returns EFAULT");

	errno = 0;
	check(ioctl(ion_fd, ION_IOC_CUSTOM, (unsigned long)0xdeadUL) == -1 &&
	      errno == EFAULT,
	      "custom bad pointer returns EFAULT");

	/* Clear traps and verify ION_IOC_CUSTOM and unknown nr=9 log traps. */
	if (access(SHIM_SYS_DIR "/clear", W_OK) == 0) {
		check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
		      "clear /sys/kernel/mtk_shim/traps");
	}

	memset(&custom, 0, sizeof(custom));
	custom.cmd = 0x1234;
	custom.arg = 0;
	errno = 0;
	check(ioctl(ion_fd, ION_IOC_CUSTOM, &custom) == -1 && errno == ENOTTY,
	      "ION_IOC_CUSTOM falls through to ENOTTY");

	errno = 0;
	check(ioctl(ion_fd, ION_UNKNOWN_NR9, 0) == -1 && errno == ENOTTY,
	      "unknown ION nr=9 (0x80044909) returns ENOTTY");

	if (read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0) {
		snprintf(needle, sizeof(needle), "0x%08lx",
			 (unsigned long)ION_IOC_CUSTOM);
		check(strstr(buf, needle) != NULL,
		      "ION_IOC_CUSTOM logged in /sys/kernel/mtk_shim/traps");

		snprintf(needle, sizeof(needle), "0x%08lx",
			 (unsigned long)ION_UNKNOWN_NR9);
		check(strstr(buf, needle) != NULL,
		      "0x80044909 logged in /sys/kernel/mtk_shim/traps");
	} else {
		check(0, "/sys/kernel/mtk_shim/traps readable");
	}
}

int main(void)
{
	char buf[4096];
	int ion_fd;

	printf("=============================================\n");
	printf("  mtk_shim_ion smoke test\n");
	printf("=============================================\n");

	if (read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf)) >= 0) {
		check(strstr(buf, "dev /dev/ion ion") != NULL,
		      "subsystems lists /dev/ion");
	} else {
		check(0, "/sys/kernel/mtk_shim/subsystems readable");
	}

	ion_fd = open(ION_DEV, O_RDWR);
	check(ion_fd >= 0, "open /dev/ion");
	if (ion_fd < 0)
		return 1;

	test_heap_query(ion_fd);
	test_alloc_share_map_sync_free(ion_fd);
	test_import_and_lifecycle(ion_fd);
	test_errors_and_traps(ion_fd);

	close(ion_fd);

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d\n", g_pass, g_fail);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
