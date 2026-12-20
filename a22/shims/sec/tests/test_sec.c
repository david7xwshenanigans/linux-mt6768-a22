// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_sec.ko.
 *
 * Tests:
 *   1. /sys/kernel/mtk_shim/{version,subsystems,traps,clear} + sec registration
 *   2. Collision checks: sec must NOT register /dev/goodix_fp, /dev/pn547, /dev/esfp0
 *   3. Module parameter introspection (enable_stubs, enable_mobicore)
 *   4. For each enabled /dev node: open, read (EOF), write, mmap (ENODEV),
 *      known stock-4.14 ioctl + unknown ioctl returning ENOTTY, and exact
 *      trap capture in /sys/kernel/mtk_shim/traps
 *   5. Compile-time ABI checks matching stock-4.14 ioctl encodings
 *   6. /sys/kernel/mtk_shim/stubs/{sec_iccc_ready,sec_tz_status,sec_knox_warranty}
 *      write/readback + sysfs trap logging
 *   7. Invalid fd boundary check (ioctl(-1) -> EBADF) and clean trap reset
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
#include <sys/stat.h>
#include <unistd.h>

#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"
#define STUBS_DIR	SHIM_SYS_DIR "/stubs"
#define PARAM_STUBS	"/sys/module/mtk_shim_sec/parameters/enable_stubs"
#define PARAM_MOBICORE	"/sys/module/mtk_shim_sec/parameters/enable_mobicore"

#ifndef _IOC_DIR
#define _IOC_DIR(cmd)	(((cmd) >> 30) & 0x3U)
#define _IOC_TYPE(cmd)	(((cmd) >> 8) & 0xffU)
#define _IOC_NR(cmd)	((cmd) & 0xffU)
#define _IOC_SIZE(cmd)	(((cmd) >> 16) & 0x3fffU)
#endif

struct tzio_mem_register {
	uint64_t size;
	uint32_t write;
} __attribute__((packed));

struct sysconf_cluster_info {
	uint32_t type;
	uint32_t nr_cpus;
	uint32_t mask;
} __attribute__((packed));

struct tzio_swd_sysconf {
	uint32_t os_version;
	uint32_t cpu_num;
	uint32_t flags;
	uint32_t nr_clusters;
	struct sysconf_cluster_info cluster_info[3];
	char version[256];
} __attribute__((packed));

struct tzio_nwd_sysconf {
	uint32_t iwi_event;
	uint32_t iwi_panic;
	uint32_t flags;
} __attribute__((packed));

struct tzio_sysconf {
	struct tzio_nwd_sysconf nwd_sysconf;
	struct tzio_swd_sysconf swd_sysconf;
} __attribute__((packed));

struct irs_ctx {
	uint32_t id;
	uint32_t func_cmd;
	uint32_t value;
};

#define TZIO_MEM_REGISTER	_IOW('c', 120, struct tzio_mem_register)
#define TZIO_GET_SYSCONF	_IOW('c', 124, struct tzio_sysconf)
#define TZIO_UIWSOCK_CONNECT	_IOW('c', 130, int)
#define IOCTL_IRS_CMD		_IOWR('h', 1, struct irs_ctx)
#define TZIC_IOCTL_GET_FUSE_REQ	_IO(0x9e, 0)
#define UNKNOWN_SEC_IOC		_IO('Q', 0xfe)

_Static_assert(TZIO_MEM_REGISTER == 0x400c6378U, "TZIO_MEM_REGISTER mismatch");
_Static_assert(TZIO_GET_SYSCONF == 0x4140637cU, "TZIO_GET_SYSCONF mismatch");
_Static_assert(TZIO_UIWSOCK_CONNECT == 0x40046382U, "TZIO_UIWSOCK_CONNECT mismatch");
_Static_assert(IOCTL_IRS_CMD == 0xc00c6801U, "IOCTL_IRS_CMD mismatch");
_Static_assert(TZIC_IOCTL_GET_FUSE_REQ == 0x00009e00U, "TZIC_IOCTL_GET_FUSE_REQ mismatch");

struct sec_dev_case {
	const char *name;
	unsigned int sample_cmd;
	int is_mobicore;
};

static const struct sec_dev_case g_devs[] = {
	{ "tzdev", TZIO_GET_SYSCONF, 0 },
	{ "tziwsock", TZIO_UIWSOCK_CONNECT, 0 },
	{ "tziwshmem", TZIO_MEM_REGISTER, 0 },
	{ "tzirs", IOCTL_IRS_CMD, 0 },
	{ "tzic", TZIC_IOCTL_GET_FUSE_REQ, 0 },
	{ "mobicore", UNKNOWN_SEC_IOC, 1 },
	{ "mobicore-user", UNKNOWN_SEC_IOC, 1 },
	{ "t-base-tui", UNKNOWN_SEC_IOC, 1 },
};

static const char * const g_sysfs_stubs[] = {
	"sec_iccc_ready",
	"sec_tz_status",
	"sec_knox_warranty",
};

static const char * const g_forbidden_devs[] = {
	"goodix_fp",
	"pn547",
	"esfp0",
};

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

static int read_bool_param(const char *path, int fallback)
{
	char buf[32];

	if (read_file(path, buf, sizeof(buf)) <= 0)
		return fallback;
	return (buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1') ? 1 : 0;
}

static void test_registration(int en_stubs, int en_mc)
{
	char buf[8192];
	char needle[128];
	size_t i;

	printf("\n=== [1] Subsystem registration & collision checks ===\n");
	check(read_file(SHIM_SYS_DIR "/version", buf, sizeof(buf)) > 0 &&
	      atoi(buf) == 1, "mtk_shim version == 1");
	check(read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf)) > 0,
	      "subsystems readable");
	check(strstr(buf, "subsys sec ") != NULL, "subsys sec registered");

	for (i = 0; i < sizeof(g_forbidden_devs) / sizeof(g_forbidden_devs[0]); i++) {
		snprintf(needle, sizeof(needle), "dev /dev/%s sec",
			 g_forbidden_devs[i]);
		check(strstr(buf, needle) == NULL, needle);
	}

	for (i = 0; i < sizeof(g_devs) / sizeof(g_devs[0]); i++) {
		int expect = g_devs[i].is_mobicore ? en_mc : en_stubs;

		snprintf(needle, sizeof(needle), "dev /dev/%s sec", g_devs[i].name);
		if (expect)
			check(strstr(buf, needle) != NULL, needle);
		else
			check(strstr(buf, needle) == NULL, "disabled node absent");
	}
}

static void test_one_dev(const struct sec_dev_case *dc, int enabled)
{
	char path[64];
	char buf[8192];
	char needle[160];
	char rw_buf[16];
	unsigned char io_buf[320];
	void *p;
	int fd, rc;

	snprintf(path, sizeof(path), "/dev/%s", dc->name);
	if (!enabled) {
		skip(path);
		return;
	}

	printf("\n--- Testing %s ---\n", path);
	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear traps");

	fd = open(path, O_RDWR);
	check(fd >= 0, "open O_RDWR");
	if (fd < 0)
		return;

	rc = (int)read(fd, rw_buf, sizeof(rw_buf));
	check(rc == 0, "read returns 0 (EOF)");

	rc = (int)write(fd, "test", 4);
	check(rc == 4, "write consumes 4 bytes");

	errno = 0;
	p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
	check(p == MAP_FAILED && errno == ENODEV, "mmap returns ENODEV");

	memset(io_buf, 0, sizeof(io_buf));
	errno = 0;
	rc = ioctl(fd, (unsigned long)dc->sample_cmd, io_buf);
	check(rc == -1 && errno == ENOTTY, "sample stock ioctl returns ENOTTY");

	errno = 0;
	rc = ioctl(fd, (unsigned long)UNKNOWN_SEC_IOC, 0UL);
	check(rc == -1 && errno == ENOTTY, "unknown ioctl returns ENOTTY");

	close(fd);

	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps populated");

	snprintf(needle, sizeof(needle), "open\tsec\t%s\t", dc->name);
	check(strstr(buf, needle) != NULL, "open trap logged");

	snprintf(needle, sizeof(needle), "read\tsec\t%s\t", dc->name);
	check(strstr(buf, needle) != NULL, "read trap logged");

	snprintf(needle, sizeof(needle), "write\tsec\t%s\t", dc->name);
	check(strstr(buf, needle) != NULL, "write trap logged");

	snprintf(needle, sizeof(needle), "mmap\tsec\t%s\t", dc->name);
	check(strstr(buf, needle) != NULL, "mmap trap logged");

	snprintf(needle, sizeof(needle),
		 "ioctl\tsec\t%s\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u\tn=1",
		 dc->name, dc->sample_cmd,
		 _IOC_DIR(dc->sample_cmd), _IOC_TYPE(dc->sample_cmd),
		 _IOC_NR(dc->sample_cmd), _IOC_SIZE(dc->sample_cmd));
	if (dc->sample_cmd != UNKNOWN_SEC_IOC) {
		check(strstr(buf, needle) != NULL,
		      "sample stock ioctl decoded in traps");
	} else {
		snprintf(needle, sizeof(needle),
			 "ioctl\tsec\t%s\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u\tn=2",
			 dc->name, UNKNOWN_SEC_IOC,
			 _IOC_DIR(UNKNOWN_SEC_IOC), _IOC_TYPE(UNKNOWN_SEC_IOC),
			 _IOC_NR(UNKNOWN_SEC_IOC), _IOC_SIZE(UNKNOWN_SEC_IOC));
		check(strstr(buf, needle) != NULL,
		      "unknown ioctl deduped with n=2 in traps");
	}
}

static void test_sysfs_stubs(int en_stubs)
{
	char path[128];
	char buf[4096];
	char needle[128];
	size_t i;

	printf("\n=== [3] /sys/kernel/mtk_shim/stubs ===\n");
	if (!en_stubs) {
		skip("enable_stubs=0");
		return;
	}

	for (i = 0; i < sizeof(g_sysfs_stubs) / sizeof(g_sysfs_stubs[0]); i++) {
		snprintf(path, sizeof(path), STUBS_DIR "/%s", g_sysfs_stubs[i]);
		check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
		      "clear before stub write");
		check(write_file(path, "1\n") == 0, g_sysfs_stubs[i]);
		check(read_file(path, buf, sizeof(buf)) > 0 &&
		      strcmp(buf, "1\n") == 0, "stub readback == 1");
		read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf));
		snprintf(needle, sizeof(needle), "sysfs\tstub\t%s\t",
			 g_sysfs_stubs[i]);
		check(strstr(buf, needle) != NULL, "sysfs stub trap logged");
	}
}

static void test_boundaries(void)
{
	char buf[4096];

	printf("\n=== [4] Boundary checks & cleanup ===\n");
	errno = 0;
	check(ioctl(-1, (unsigned long)UNKNOWN_SEC_IOC, 0UL) == -1 &&
	      errno == EBADF, "ioctl(-1) returns EBADF");
	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "final clear");
	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) == 0,
	      "traps empty after final clear");
}

int main(void)
{
	int en_stubs, en_mc;
	size_t i;

	printf("=============================================\n");
	printf("  mtk_shim_sec smoke test\n");
	printf("=============================================\n");
	if (access(SHIM_SYS_DIR "/version", F_OK) != 0) {
		printf("[FAIL] %s missing (is mtk_shim_core.ko loaded?)\n",
		       SHIM_SYS_DIR);
		return 1;
	}

	en_stubs = read_bool_param(PARAM_STUBS, 1);
	en_mc = read_bool_param(PARAM_MOBICORE, 0);
	printf("Detected params: enable_stubs=%d enable_mobicore=%d\n",
	       en_stubs, en_mc);

	test_registration(en_stubs, en_mc);

	printf("\n=== [2] Device fops & ioctl trap verification ===\n");
	for (i = 0; i < sizeof(g_devs) / sizeof(g_devs[0]); i++)
		test_one_dev(&g_devs[i], g_devs[i].is_mobicore ? en_mc : en_stubs);

	test_sysfs_stubs(en_stubs);
	test_boundaries();

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d  SKIP=%d\n", g_pass, g_fail, g_skip);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
