// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_ashmem.ko (/dev/ashmem).
 *
 * Tests:
 *   1. Default/custom name get/set, truncation, post-mmap immutability
 *   2. Size get/set, boundary sizes (0, unaligned, overflow), post-mmap lock
 *   3. mmap read/write sharing across MAP_SHARED, MAP_PRIVATE COW, read()
 *   4. Prot mask narrowing, expansion rejection, mmap EPERM enforcement
 *   5. Pin/unpin/get_pin_status including split/merge/zero-len/invalid args
 *   6. ASHMEM_PURGE_ALL_CACHES + ASHMEM_WAS_PURGED verification + zeroed page
 *   7. Invalid fd (EBADF), bad pointers (EFAULT), unhandled ioctl (ENOTTY)
 *   8. /sys/kernel/mtk_shim/traps check for unhandled ashmem ioctl capture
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

#include "ashmem_uapi_a22.h"

#define ASHMEM_DEV	"/dev/ashmem"
#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"
#define UNKNOWN_IOC	_IO(__ASHMEMIOC, 0x7f)

static int g_pass;
static int g_fail;
static int g_skip;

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

static void skip(const char *name)
{
	g_skip++;
	printf("  [SKIP] %s\n", name);
}

static int read_text_file(const char *path, char *buf, size_t len)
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

static int write_text_file(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, val, strlen(val));
	close(fd);
	return n == (ssize_t)strlen(val) ? 0 : -1;
}

static void test_name_and_size(void)
{
	char name[ASHMEM_NAME_LEN];
	char long_name[ASHMEM_NAME_LEN];
	int fd;
	void *p;
	size_t page = (size_t)sysconf(_SC_PAGESIZE);

	printf("\n=== [1] Name & Size management ===\n");
	fd = open(ASHMEM_DEV, O_RDWR);
	check(fd >= 0, "open /dev/ashmem");
	if (fd < 0)
		return;

	memset(name, 0, sizeof(name));
	check(ioctl(fd, ASHMEM_GET_NAME, name) == 0 &&
	      strcmp(name, ASHMEM_NAME_DEF) == 0,
	      "default name == dev/ashmem");

	check(ioctl(fd, ASHMEM_GET_SIZE, 0) == 0, "initial size == 0");

	check(ioctl(fd, ASHMEM_SET_NAME, "a22_smoke") == 0, "SET_NAME a22_smoke");
	memset(name, 0, sizeof(name));
	check(ioctl(fd, ASHMEM_GET_NAME, name) == 0 &&
	      strcmp(name, "a22_smoke") == 0,
	      "GET_NAME returns a22_smoke");

	memset(long_name, 'A', sizeof(long_name));
	check(ioctl(fd, ASHMEM_SET_NAME, long_name) == 0,
	      "SET_NAME full 256-byte unterminated buffer");
	memset(name, 0, sizeof(name));
	check(ioctl(fd, ASHMEM_GET_NAME, name) == 0 &&
	      strlen(name) == ASHMEM_NAME_LEN - 1,
	      "GET_NAME truncated to ASHMEM_NAME_LEN - 1");

	errno = 0;
	check(ioctl(fd, ASHMEM_SET_NAME, NULL) == -1 && errno == EFAULT,
	      "SET_NAME(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, ASHMEM_GET_NAME, NULL) == -1 && errno == EFAULT,
	      "GET_NAME(NULL) returns EFAULT");

	errno = 0;
	check(ioctl(fd, ASHMEM_SET_SIZE, SIZE_MAX) == -1 && errno == EINVAL,
	      "SET_SIZE(SIZE_MAX) returns EINVAL");

	check(ioctl(fd, ASHMEM_SET_SIZE, 0) == 0, "SET_SIZE(0) succeeds");
	errno = 0;
	p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check(p == MAP_FAILED && errno == EINVAL, "mmap with size=0 returns EINVAL");

	check(ioctl(fd, ASHMEM_SET_SIZE, page - 17) == 0,
	      "SET_SIZE unaligned (page - 17)");
	check((size_t)ioctl(fd, ASHMEM_GET_SIZE, 0) == page - 17,
	      "GET_SIZE returns exact unaligned size");

	p = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	errno = 0;
	check(p == MAP_FAILED, "mmap larger than PAGE_ALIGN(size) fails");

	p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check(p != MAP_FAILED, "mmap succeeds for PAGE_ALIGN(size)");
	if (p != MAP_FAILED) {
		errno = 0;
		check(ioctl(fd, ASHMEM_SET_NAME, "after_mmap") == -1 &&
		      errno == EINVAL,
		      "SET_NAME after mmap returns EINVAL");
		errno = 0;
		check(ioctl(fd, ASHMEM_SET_SIZE, page * 2) == -1 &&
		      errno == EINVAL,
		      "SET_SIZE after mmap returns EINVAL");
		munmap(p, page);
	}

	close(fd);
}

static void test_mmap_and_read(void)
{
	size_t page = (size_t)sysconf(_SC_PAGESIZE);
	size_t sz = page * 2;
	unsigned char *p1, *p2, *pp;
	char rbuf[64];
	ssize_t n;
	int fd;

	printf("\n=== [2] mmap shared/private read/write & read() ===\n");
	fd = open(ASHMEM_DEV, O_RDWR);
	check(fd >= 0, "open for mmap rw");
	if (fd < 0)
		return;

	errno = 0;
	check(read(fd, rbuf, sizeof(rbuf)) == 0, "read() before SET_SIZE returns EOF");

	check(ioctl(fd, ASHMEM_SET_SIZE, sz) == 0, "SET_SIZE 2 pages");
	errno = 0;
	check(read(fd, rbuf, sizeof(rbuf)) == -1 && errno == EBADF,
	      "read() before mmap returns EBADF");

	errno = 0;
	check(write(fd, "abc", 3) == -1 && errno == EINVAL,
	      "write() returns EINVAL");

	p1 = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	p2 = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check(p1 != MAP_FAILED && p2 != MAP_FAILED, "two MAP_SHARED mappings");
	if (p1 == MAP_FAILED || p2 == MAP_FAILED) {
		if (p1 != MAP_FAILED)
			munmap(p1, sz);
		if (p2 != MAP_FAILED)
			munmap(p2, sz);
		close(fd);
		return;
	}

	memcpy(p1, "hello-ashmem-shared", 20);
	check(memcmp(p2, "hello-ashmem-shared", 20) == 0,
	      "MAP_SHARED write visible across mappings");

	memset(rbuf, 0, sizeof(rbuf));
	n = read(fd, rbuf, 19);
	check(n == 19 && memcmp(rbuf, "hello-ashmem-shared", 19) == 0,
	      "read() returns mapped shmem contents");

	pp = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	check(pp != MAP_FAILED, "MAP_PRIVATE mapping");
	if (pp != MAP_FAILED) {
		memcpy(pp, "PRIVATE", 7);
		check(memcmp(p1, "hello-ashmem-shared", 20) == 0,
		      "MAP_PRIVATE write does not modify shared backing");
		munmap(pp, page);
	}

	errno = 0;
	check(mmap(NULL, page, PROT_READ, MAP_SHARED, fd, (off_t)sz) == MAP_FAILED &&
	      errno == EINVAL,
	      "mmap past end returns EINVAL");

	munmap(p1, sz);
	munmap(p2, sz);
	close(fd);
}

static void test_prot_mask(void)
{
	size_t page = (size_t)sysconf(_SC_PAGESIZE);
	int fd;
	long mask;
	void *p;

	printf("\n=== [3] Protection mask narrowing ===\n");
	fd = open(ASHMEM_DEV, O_RDWR);
	check(fd >= 0, "open for prot test");
	if (fd < 0)
		return;

	mask = ioctl(fd, ASHMEM_GET_PROT_MASK, 0);
	check(mask == (PROT_READ | PROT_WRITE | PROT_EXEC),
	      "default prot mask is RWX");

	check(ioctl(fd, ASHMEM_SET_SIZE, page) == 0, "SET_SIZE 1 page");
	check(ioctl(fd, ASHMEM_SET_PROT_MASK, PROT_READ | PROT_WRITE) == 0,
	      "narrow prot mask to RW");
	check(ioctl(fd, ASHMEM_GET_PROT_MASK, 0) == (PROT_READ | PROT_WRITE),
	      "GET_PROT_MASK returns RW");

	errno = 0;
	check(ioctl(fd, ASHMEM_SET_PROT_MASK,
		    PROT_READ | PROT_WRITE | PROT_EXEC) == -1 && errno == EINVAL,
	      "expanding prot mask back to RWX returns EINVAL");

	check(ioctl(fd, ASHMEM_SET_PROT_MASK, PROT_READ) == 0,
	      "narrow prot mask to R");
	errno = 0;
	p = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check(p == MAP_FAILED && errno == EPERM,
	      "mmap RW when prot mask is R returns EPERM");

	p = mmap(NULL, page, PROT_READ, MAP_SHARED, fd, 0);
	check(p != MAP_FAILED, "mmap R when prot mask is R succeeds");
	if (p != MAP_FAILED) {
		errno = 0;
		check(mprotect(p, page, PROT_READ | PROT_WRITE) == -1 &&
		      errno == EACCES,
		      "mprotect RW denied by cleared VM_MAYWRITE");
		munmap(p, page);
	}

	close(fd);
}

static void test_pin_unpin_purge(void)
{
	size_t page = (size_t)sysconf(_SC_PAGESIZE);
	size_t sz = page * 4;
	struct ashmem_pin pin;
	unsigned char *p;
	int fd, rc;

	printf("\n=== [4] Pin / Unpin / Get Pin Status / Purge ===\n");
	fd = open(ASHMEM_DEV, O_RDWR);
	check(fd >= 0, "open for pin test");
	if (fd < 0)
		return;

	check(ioctl(fd, ASHMEM_SET_SIZE, sz) == 0, "SET_SIZE 4 pages");

	pin.offset = 0;
	pin.len = (uint32_t)page;
	errno = 0;
	check(ioctl(fd, ASHMEM_PIN, &pin) == -1 && errno == EINVAL,
	      "PIN before mmap returns EINVAL");

	p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check(p != MAP_FAILED, "mmap 4 pages");
	if (p == MAP_FAILED) {
		close(fd);
		return;
	}

	memset(p, 0x5a, sz);

	pin.offset = 0;
	pin.len = 0;
	check(ioctl(fd, ASHMEM_GET_PIN_STATUS, &pin) == ASHMEM_IS_PINNED,
	      "entire region starts pinned");

	/* Invalid pin args */
	pin.offset = 123;
	pin.len = (uint32_t)page;
	errno = 0;
	check(ioctl(fd, ASHMEM_UNPIN, &pin) == -1 && errno == EINVAL,
	      "UNPIN unaligned offset returns EINVAL");

	pin.offset = (uint32_t)sz;
	pin.len = 0;
	errno = 0;
	check(ioctl(fd, ASHMEM_UNPIN, &pin) == -1 && errno == EINVAL,
	      "UNPIN offset==size len==0 returns EINVAL");

	pin.offset = (uint32_t)sz;
	pin.len = (uint32_t)page;
	errno = 0;
	check(ioctl(fd, ASHMEM_UNPIN, &pin) == -1 && errno == EINVAL,
	      "UNPIN out of bounds returns EINVAL");

	errno = 0;
	check(ioctl(fd, ASHMEM_PIN, NULL) == -1 && errno == EFAULT,
	      "PIN(NULL) returns EFAULT");

	/* Unpin pages [0..3], pin middle [1..2] (tests split), check status */
	pin.offset = 0;
	pin.len = (uint32_t)sz;
	check(ioctl(fd, ASHMEM_UNPIN, &pin) == 0, "UNPIN [0..3]");
	check(ioctl(fd, ASHMEM_GET_PIN_STATUS, &pin) == ASHMEM_IS_UNPINNED,
	      "status [0..3] is unpinned");

	pin.offset = (uint32_t)page;
	pin.len = (uint32_t)(page * 2);
	check(ioctl(fd, ASHMEM_PIN, &pin) == ASHMEM_NOT_PURGED,
	      "PIN middle [1..2] splits range and reports NOT_PURGED");
	check(ioctl(fd, ASHMEM_GET_PIN_STATUS, &pin) == ASHMEM_IS_PINNED,
	      "middle [1..2] is pinned");

	pin.offset = 0;
	pin.len = (uint32_t)page;
	check(ioctl(fd, ASHMEM_GET_PIN_STATUS, &pin) == ASHMEM_IS_UNPINNED,
	      "head [0] remains unpinned");

	pin.offset = (uint32_t)(page * 3);
	pin.len = (uint32_t)page;
	check(ioctl(fd, ASHMEM_GET_PIN_STATUS, &pin) == ASHMEM_IS_UNPINNED,
	      "tail [3] remains unpinned");

	/* Re-unpin [1..2] to merge back with [0] and [3], then purge */
	pin.offset = (uint32_t)page;
	pin.len = (uint32_t)(page * 2);
	check(ioctl(fd, ASHMEM_UNPIN, &pin) == 0, "UNPIN [1..2] merges ranges");

	/* Re-pin [1..1] before purge so we verify pinned page keeps data */
	pin.offset = (uint32_t)page;
	pin.len = (uint32_t)page;
	check(ioctl(fd, ASHMEM_PIN, &pin) == ASHMEM_NOT_PURGED, "PIN [1] before purge");

	rc = ioctl(fd, ASHMEM_PURGE_ALL_CACHES, 0);
	if (geteuid() == 0) {
		check(rc >= 3, "PURGE_ALL_CACHES frees >= 3 unpinned pages");
		pin.offset = 0;
		pin.len = (uint32_t)page;
		check(ioctl(fd, ASHMEM_PIN, &pin) == ASHMEM_WAS_PURGED,
		      "PIN [0] after purge reports ASHMEM_WAS_PURGED");
		check(p[0] == 0, "purged page [0] is zero-filled on refault");
		check(p[page] == 0x5a, "pinned page [1] preserved 0x5a");
		pin.offset = (uint32_t)(page * 2);
		pin.len = (uint32_t)(page * 2);
		check(ioctl(fd, ASHMEM_PIN, &pin) == ASHMEM_WAS_PURGED,
		      "PIN [2..3] after purge reports ASHMEM_WAS_PURGED");
	} else {
		check(rc == -1 && errno == EPERM,
		      "PURGE_ALL_CACHES requires CAP_SYS_ADMIN");
	}

	munmap(p, sz);
	close(fd);
}

static void test_errors_and_traps(void)
{
	char buf[8192];
	char needle[128];
	int fd, rc;

	printf("\n=== [5] Invalid args & /sys/kernel/mtk_shim/traps ===\n");
	errno = 0;
	check(ioctl(-1, ASHMEM_GET_SIZE, 0) == -1 && errno == EBADF,
	      "ioctl(-1) returns EBADF");

	if (access(SHIM_SYS_DIR "/clear", W_OK) != 0) {
		skip(SHIM_SYS_DIR " unavailable for trap verification");
		return;
	}

	check(write_text_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
	      "clear trap table");

	fd = open(ASHMEM_DEV, O_RDWR);
	check(fd >= 0, "open for unknown ioctl trap test");
	if (fd < 0)
		return;

	errno = 0;
	rc = ioctl(fd, UNKNOWN_IOC, 0x1234UL);
	check(rc == -1 && errno == ENOTTY, "unhandled ioctl returns ENOTTY");
	close(fd);

	check(read_text_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps file populated");
	snprintf(needle, sizeof(needle), "0x%08lx", (unsigned long)UNKNOWN_IOC);
	check(strstr(buf, "ashmem") != NULL && strstr(buf, needle) != NULL,
	      "unhandled ashmem ioctl logged in /sys/kernel/mtk_shim/traps");
}

int main(void)
{
	printf("=============================================\n");
	printf("  mtk_shim_ashmem smoke test\n");
	printf("=============================================\n");
	if (access(ASHMEM_DEV, F_OK) != 0) {
		printf("[FAIL] %s missing (is mtk_shim_ashmem.ko loaded?)\n",
		       ASHMEM_DEV);
		return 1;
	}

	test_name_and_size();
	test_mmap_and_read();
	test_prot_mask();
	test_pin_unpin_purge();
	test_errors_and_traps();

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d  SKIP=%d\n", g_pass, g_fail, g_skip);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
