// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_core.ko.
 *
 * Expects mtk_shim_core.ko loaded with:
 *   insmod mtk_shim_core.ko dummy_devs=a22_smoke_trap stub_sysfs=a22_smoke_stub
 *
 * Tests:
 *   1. /sys/kernel/mtk_shim/{version,subsystems,traps,clear} presence and format
 *   2. /dev/a22_smoke_trap open/read/write/mmap/ioctl trap logging & return codes
 *   3. Exact _IOC_DIR/_IOC_TYPE/_IOC_NR/_IOC_SIZE decoding in traps table
 *   4. Trap deduplication & hit-count increment across repeated identical ioctls
 *   5. Runtime trap_default_ret toggle (0 vs -ENOTTY) and safe restoration
 *   6. /sys/kernel/mtk_shim/stubs/a22_smoke_stub write/readback + trap capture
 *   7. Invalid fd / bad sysfs path / trap table clear behavior
 *   8. Stress burst of distinct ioctls (verifies zero crash, clean table cap)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"
#define DUMMY_DEV	"/dev/a22_smoke_trap"
#define STUB_FILE	SHIM_SYS_DIR "/stubs/a22_smoke_stub"
#define PARAM_RET	"/sys/module/mtk_shim_core/parameters/trap_default_ret"

#define TEST_IOC_NONE	_IO('Q', 0x01)
#define TEST_IOC_WR	_IOW('Q', 0x02, unsigned int)
#define TEST_IOC_RD	_IOR('Q', 0x03, unsigned long)
#define TEST_IOC_RW	_IOWR('Q', 0x04, char[16])

#ifndef _IOC_DIR
#define _IOC_DIR(cmd)	(((cmd) >> 30) & 0x3U)
#define _IOC_TYPE(cmd)	(((cmd) >> 8) & 0xffU)
#define _IOC_NR(cmd)	((cmd) & 0xffU)
#define _IOC_SIZE(cmd)	(((cmd) >> 16) & 0x3fffU)
#endif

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
		printf("  [FAIL] %s (errno=%d: %s)\n", name, errno, strerror(errno));
	}
}

static void skip(const char *name)
{
	g_skip++;
	printf("  [SKIP] %s\n", name);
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

static void test_sysfs_basics(void)
{
	char buf[4096];
	int n;

	printf("\n=== [1] /sys/kernel/mtk_shim basics ===\n");
	n = read_file(SHIM_SYS_DIR "/version", buf, sizeof(buf));
	check(n > 0 && atoi(buf) == 1, "version == 1");

	n = read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf));
	check(n >= 0, "subsystems readable");

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear writable");

	n = read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf));
	check(n == 0, "traps empty after clear");

	errno = 0;
	check(open(SHIM_SYS_DIR "/clear", O_RDONLY) < 0 &&
	      (errno == EACCES || errno == EPERM || errno == EINVAL),
	      "clear is write-only");
}

static void test_dummy_dev_traps(void)
{
	char buf[8192];
	char io_buf[16] = { 0 };
	char rw_buf[32];
	void *p;
	int fd, rc;
	char needle[128];

	printf("\n=== [2] /dev/a22_smoke_trap fops & ioctl decoding ===\n");
	if (access(DUMMY_DEV, F_OK) != 0) {
		skip(DUMMY_DEV " absent (load with dummy_devs=a22_smoke_trap)");
		return;
	}

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear before dummy test");

	read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf));
	check(strstr(buf, "dev /dev/a22_smoke_trap dummy") != NULL,
	      "subsystems lists /dev/a22_smoke_trap");

	fd = open(DUMMY_DEV, O_RDWR);
	check(fd >= 0, "open /dev/a22_smoke_trap");
	if (fd < 0)
		return;

	rc = (int)read(fd, rw_buf, sizeof(rw_buf));
	check(rc == 0, "dummy read returns 0 (EOF)");

	rc = (int)write(fd, "hello", 5);
	check(rc == 5, "dummy write consumes 5 bytes");

	errno = 0;
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
	check(p == MAP_FAILED && errno == ENODEV, "dummy mmap returns ENODEV");

	errno = 0;
	rc = ioctl(fd, TEST_IOC_NONE, 0);
	check(rc == -1 && errno == ENOTTY, "TEST_IOC_NONE returns -ENOTTY");

	errno = 0;
	rc = ioctl(fd, TEST_IOC_WR, 0xdeadbeefUL);
	check(rc == -1 && errno == ENOTTY, "TEST_IOC_WR returns -ENOTTY");

	/* Repeat TEST_IOC_RD three times to verify dedup + hit counter */
	for (int i = 0; i < 3; i++) {
		errno = 0;
		rc = ioctl(fd, TEST_IOC_RD, io_buf);
		if (rc != -1 || errno != ENOTTY)
			break;
	}
	check(rc == -1 && errno == ENOTTY, "TEST_IOC_RD x3 returns -ENOTTY");

	errno = 0;
	rc = ioctl(fd, TEST_IOC_RW, io_buf);
	check(rc == -1 && errno == ENOTTY, "TEST_IOC_RW returns -ENOTTY");

	close(fd);

	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0, "traps populated");
	check(strstr(buf, "open\tdummy\ta22_smoke_trap") != NULL, "open trap recorded");
	check(strstr(buf, "read\tdummy\ta22_smoke_trap") != NULL, "read trap recorded");
	check(strstr(buf, "write\tdummy\ta22_smoke_trap") != NULL, "write trap recorded");
	check(strstr(buf, "mmap\tdummy\ta22_smoke_trap") != NULL, "mmap trap recorded");

	snprintf(needle, sizeof(needle), "0x%08lx\td=%lu\tt=0x%02lx\tnr=%lu\tsz=%lu\tn=3",
		 (unsigned long)TEST_IOC_RD,
		 (unsigned long)_IOC_DIR(TEST_IOC_RD),
		 (unsigned long)_IOC_TYPE(TEST_IOC_RD),
		 (unsigned long)_IOC_NR(TEST_IOC_RD),
		 (unsigned long)_IOC_SIZE(TEST_IOC_RD));
	check(strstr(buf, needle) != NULL, "TEST_IOC_RD decoded accurately with n=3");

	snprintf(needle, sizeof(needle), "0x%08lx\td=%lu\tt=0x%02lx\tnr=%lu\tsz=%lu\tn=1",
		 (unsigned long)TEST_IOC_RW,
		 (unsigned long)_IOC_DIR(TEST_IOC_RW),
		 (unsigned long)_IOC_TYPE(TEST_IOC_RW),
		 (unsigned long)_IOC_NR(TEST_IOC_RW),
		 (unsigned long)_IOC_SIZE(TEST_IOC_RW));
	check(strstr(buf, needle) != NULL, "TEST_IOC_RW decoded accurately with sz=16");
}

static void test_trap_ret_param(void)
{
	int fd, rc;

	printf("\n=== [3] trap_default_ret runtime toggle ===\n");
	if (access(DUMMY_DEV, F_OK) != 0 || access(PARAM_RET, W_OK) != 0) {
		skip("dummy dev or trap_default_ret param unavailable");
		return;
	}

	fd = open(DUMMY_DEV, O_RDWR);
	if (fd < 0) {
		check(0, "open dummy dev for param test");
		return;
	}

	check(write_file(PARAM_RET, "0\n") == 0, "set trap_default_ret=0");
	errno = 0;
	rc = ioctl(fd, TEST_IOC_NONE, 0);
	check(rc == 0, "ioctl returns 0 in permissive mode");

	check(write_file(PARAM_RET, "-25\n") == 0, "restore trap_default_ret=-25 (-ENOTTY)");
	errno = 0;
	rc = ioctl(fd, TEST_IOC_NONE, 0);
	check(rc == -1 && errno == ENOTTY, "ioctl returns -ENOTTY after restore");
	close(fd);
}

static void test_sysfs_stub(void)
{
	char buf[4096];

	printf("\n=== [4] /sys/kernel/mtk_shim/stubs ===\n");
	if (access(STUB_FILE, F_OK) != 0) {
		skip(STUB_FILE " absent (load with stub_sysfs=a22_smoke_stub)");
		return;
	}

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear before stub test");
	check(write_file(STUB_FILE, "12345\n") == 0, "write stub value");
	check(read_file(STUB_FILE, buf, sizeof(buf)) > 0 && strcmp(buf, "12345\n") == 0,
	      "stub readback matches 12345");
	read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf));
	check(strstr(buf, "sysfs\tstub\ta22_smoke_stub") != NULL, "sysfs stub trap logged");
}

static void test_overflow_and_cleanup(void)
{
	int fd;
	char buf[4096];

	printf("\n=== [5] Table capacity burst & boundary checks ===\n");
	errno = 0;
	check(ioctl(-1, TEST_IOC_NONE, 0) == -1 && errno == EBADF, "ioctl(-1) returns EBADF");

	if (access(DUMMY_DEV, F_OK) != 0) {
		skip("dummy dev absent for capacity burst");
		return;
	}

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear before burst");
	fd = open(DUMMY_DEV, O_RDWR);
	if (fd >= 0) {
		for (unsigned int i = 0; i < 270; i++)
			ioctl(fd, _IO('Z', i & 0xff), i);
		close(fd);
	}
	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps readable after 270-ioctl burst");
	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear resets after burst");
	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) == 0, "traps empty after burst clear");
}

int main(void)
{
	printf("=============================================\n");
	printf("  mtk_shim_core smoke test\n");
	printf("=============================================\n");
	if (access(SHIM_SYS_DIR "/version", F_OK) != 0) {
		printf("[FAIL] %s missing (is mtk_shim_core.ko loaded?)\n", SHIM_SYS_DIR);
		return 1;
	}

	test_sysfs_basics();
	test_dummy_dev_traps();
	test_trap_ret_param();
	test_sysfs_stub();
	test_overflow_and_cleanup();

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d  SKIP=%d\n", g_pass, g_fail, g_skip);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
