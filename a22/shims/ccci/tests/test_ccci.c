// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_ccci.ko.
 *
 * Expects mtk_shim_core.ko and mtk_shim_ccci.ko loaded with default
 * enable_devs=1.
 *
 * Tests:
 *   1. /sys/kernel/mtk_shim registration & /sys/kernel/mtk_shim/stubs knob
 *   2. open/read/write/mmap/close across all 7 registered MD1 control nodes
 *   3. Every implemented CCCI_IOC_* ('C' magic) ioctl (exact ABI checks)
 *   4. Roundtrip state setters/getters (boot mode, md_img_exist) + restore
 *   5. Offline -ENODEV behavior for SMEM/CCB data commands
 *   6. EFAULT, EBADF, EINVAL, ENOTTY error paths
 *   7. Unhandled CCCI _IO() commands and ALSA/PDIC 'C' collision trapping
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

#include "ccci_uapi_a22.h"

#define SHIM_SYS_DIR		"/sys/kernel/mtk_shim"
#define CCCI_STUB_FILE		SHIM_SYS_DIR "/stubs/ccci_md_state"

/* Unhandled commands from harness/slices/0x43.md that must trap */
#define CCCI_RAW_MD_RESET	_IO(CCCI_IOC_MAGIC, 0)
#define CCCI_RAW_DO_STOP_MD	_IO(CCCI_IOC_MAGIC, 12)
#define CCCI_RAW_DO_START_MD	_IO(CCCI_IOC_MAGIC, 13)
#define ALSA_COLLISION_E3	0xc00843e3U
#define ALSA_COLLISION_E4	0xc00843e4U
#define PDIC_COLLISION_00	0xc0104300U

#ifndef _IOC_DIR
#define _IOC_DIR(cmd)		(((cmd) >> 30) & 0x3U)
#define _IOC_TYPE(cmd)		(((cmd) >> 8) & 0xffU)
#define _IOC_NR(cmd)		((cmd) & 0xffU)
#define _IOC_SIZE(cmd)		(((cmd) >> 16) & 0x3fffU)
#endif

_Static_assert(sizeof(struct ccci_ccb_config) == 24, "ccci_ccb_config size");
_Static_assert(sizeof(struct ccb_ctrl_info) == 16, "ccb_ctrl_info size");
_Static_assert(CCCI_IOC_GET_MD_STATE == 0x80044301U, "GET_MD_STATE");
_Static_assert(CCCI_IOC_GET_MD_INFO == 0x80044308U, "GET_MD_INFO");
_Static_assert(CCCI_IOC_GET_MD_EX_TYPE == 0x80044309U, "GET_MD_EX_TYPE");
_Static_assert(CCCI_IOC_GET_SIM_TYPE == 0x8004431aU, "GET_SIM_TYPE");
_Static_assert(CCCI_IOC_ENABLE_GET_SIM_TYPE == 0x4004431bU, "ENABLE_GET_SIM_TYPE");
_Static_assert(CCCI_IOC_SET_MD_IMG_EXIST == 0x4004431dU, "SET_MD_IMG_EXIST");
_Static_assert(CCCI_IOC_GET_MD_IMG_EXIST == 0x8004431eU, "GET_MD_IMG_EXIST");
_Static_assert(CCCI_IOC_GET_MD_TYPE == 0x8004431fU, "GET_MD_TYPE");
_Static_assert(CCCI_IOC_GET_MD_TYPE_SAVING == 0x80044321U, "GET_MD_TYPE_SAVING");
_Static_assert(CCCI_IOC_GET_EXT_MD_POST_FIX == 0x80044322U, "GET_EXT_MD_POST_FIX");
_Static_assert(CCCI_IOC_GET_MD_PROTOCOL_TYPE == 0x8010432aU, "GET_MD_PROTOCOL_TYPE");
_Static_assert(CCCI_IOC_SIM_LOCK_RANDOM_PATTERN == 0x4004432eU, "SIM_LOCK_RANDOM_PATTERN");
_Static_assert(CCCI_IOC_SET_BOOT_DATA == 0x4040432fU, "SET_BOOT_DATA");
_Static_assert(CCCI_IOC_SMEM_BASE == 0x80044330U, "SMEM_BASE");
_Static_assert(CCCI_IOC_SMEM_TX_NOTIFY == 0x40044332U, "SMEM_TX_NOTIFY");
_Static_assert(CCCI_IOC_SMEM_RX_POLL == 0x80044333U, "SMEM_RX_POLL");
_Static_assert(CCCI_IOC_SMEM_GET_STATE == 0x80044335U, "SMEM_GET_STATE");
_Static_assert(CCCI_IOC_SET_MD_BOOT_MODE == 0x4004433aU, "SET_MD_BOOT_MODE");
_Static_assert(CCCI_IOC_GET_MD_BOOT_MODE == 0x8004433bU, "GET_MD_BOOT_MODE");
_Static_assert(CCCI_IOC_GET_CCB_CONFIG_LENGTH == 0x8004433fU, "GET_CCB_CONFIG_LENGTH");
_Static_assert(CCCI_IOC_GET_CCB_CONFIG == 0xc0184340U, "GET_CCB_CONFIG");
_Static_assert(CCCI_IOC_CCB_CTRL_INFO == 0xc0104347U, "CCB_CTRL_INFO");
_Static_assert(CCCI_IOC_GET_MDINIT_KILLED == 0x80044348U, "GET_MDINIT_KILLED");

static const char *const g_ccci_devs[] = {
	"ccci_md1_sta",
	"ccci_ioctl0",
	"ccci_ioctl1",
	"ccci_rpc",
	"ccci_fs",
	"ccci_monitor",
	"ttyC0",
};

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

static void test_registration_and_sysfs(void)
{
	char buf[8192];
	char needle[128];
	size_t i;

	printf("\n=== [1] Registration & sysfs stubs ===\n");
	check(read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf)) > 0,
	      "subsystems readable");
	check(strstr(buf, "subsys ccci ") != NULL,
	      "subsys ccci registered");

	for (i = 0; i < sizeof(g_ccci_devs) / sizeof(g_ccci_devs[0]); i++) {
		snprintf(needle, sizeof(needle), "dev /dev/%s ccci",
			 g_ccci_devs[i]);
		check(strstr(buf, needle) != NULL, needle);
	}

	check(access(CCCI_STUB_FILE, R_OK | W_OK) == 0,
	      "ccci_md_state stub accessible under /sys/kernel/mtk_shim/stubs/");
	check(read_file(CCCI_STUB_FILE, buf, sizeof(buf)) > 0,
	      "ccci_md_state stub readable");
}

static void test_dev_open_close(void)
{
	char path[64];
	char rw[16];
	void *p;
	int fd;
	size_t i;

	printf("\n=== [2] Device node open/read/write/mmap/close ===\n");
	for (i = 0; i < sizeof(g_ccci_devs) / sizeof(g_ccci_devs[0]); i++) {
		snprintf(path, sizeof(path), "/dev/%s", g_ccci_devs[i]);
		fd = open(path, O_RDWR);
		check(fd >= 0, path);
		if (fd < 0)
			continue;
		check(read(fd, rw, sizeof(rw)) == 0, "read returns 0 (EOF)");
		check(write(fd, "ok", 2) == 2, "write consumes 2 bytes");
		errno = 0;
		p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
		check(p == MAP_FAILED && errno == ENODEV,
		      "mmap returns -ENODEV");
		close(fd);
	}
}

static void check_u32_query_zero(int fd, unsigned long cmd, const char *name)
{
	unsigned int val = 0xdeadbeefU;
	int rc;

	errno = 0;
	rc = ioctl(fd, cmd, &val);
	check(rc == 0 && val == 0U, name);
}

static void test_all_ioctls(void)
{
	int fd, rc;
	unsigned int val;
	unsigned int boot_data[CCCI_BOOT_DATA_WORDS];
	char proto[CCCI_PROTOCOL_TYPE_LEN];
	char zeros[CCCI_PROTOCOL_TYPE_LEN];
	struct ccci_ccb_config ccb_cfg;
	struct ccb_ctrl_info ctrl_info;
	size_t i;

	printf("\n=== [3] All verified CCCI_IOC_* ioctls ===\n");
	fd = open("/dev/ccci_md1_sta", O_RDWR);
	check(fd >= 0, "open /dev/ccci_md1_sta for ioctl tests");
	if (fd < 0)
		return;

	check_u32_query_zero(fd, CCCI_IOC_GET_MD_STATE,
			     "CCCI_IOC_GET_MD_STATE == 0 (invalid/offline)");
	check_u32_query_zero(fd, CCCI_IOC_GET_MD_INFO,
			     "CCCI_IOC_GET_MD_INFO == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_MD_EX_TYPE,
			     "CCCI_IOC_GET_MD_EX_TYPE == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_SIM_TYPE,
			     "CCCI_IOC_GET_SIM_TYPE == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_MD_TYPE,
			     "CCCI_IOC_GET_MD_TYPE == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_MD_TYPE_SAVING,
			     "CCCI_IOC_GET_MD_TYPE_SAVING == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_EXT_MD_POST_FIX,
			     "CCCI_IOC_GET_EXT_MD_POST_FIX == 0");
	check_u32_query_zero(fd, CCCI_IOC_SMEM_BASE,
			     "CCCI_IOC_SMEM_BASE == 0");
	check_u32_query_zero(fd, CCCI_IOC_SMEM_GET_STATE,
			     "CCCI_IOC_SMEM_GET_STATE == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_CCB_CONFIG_LENGTH,
			     "CCCI_IOC_GET_CCB_CONFIG_LENGTH == 0");
	check_u32_query_zero(fd, CCCI_IOC_GET_MDINIT_KILLED,
			     "CCCI_IOC_GET_MDINIT_KILLED == 0");

	memset(proto, 0xaa, sizeof(proto));
	memset(zeros, 0, sizeof(zeros));
	errno = 0;
	rc = ioctl(fd, CCCI_IOC_GET_MD_PROTOCOL_TYPE, proto);
	check(rc == 0 && memcmp(proto, zeros, sizeof(proto)) == 0,
	      "CCCI_IOC_GET_MD_PROTOCOL_TYPE returns zeroed 16 bytes");

	val = 1U;
	errno = 0;
	check(ioctl(fd, CCCI_IOC_ENABLE_GET_SIM_TYPE, &val) == 0,
	      "CCCI_IOC_ENABLE_GET_SIM_TYPE succeeds");

	val = 0x12345678U;
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SIM_LOCK_RANDOM_PATTERN, &val) == 0,
	      "CCCI_IOC_SIM_LOCK_RANDOM_PATTERN succeeds");

	for (i = 0; i < CCCI_BOOT_DATA_WORDS; i++)
		boot_data[i] = (unsigned int)(0xa000U + i);
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SET_BOOT_DATA, boot_data) == 0,
	      "CCCI_IOC_SET_BOOT_DATA (64 bytes) succeeds");

	val = 0x5U;
	check(ioctl(fd, CCCI_IOC_SET_MD_IMG_EXIST, &val) == 0,
	      "CCCI_IOC_SET_MD_IMG_EXIST sets 5");
	val = 0U;
	check(ioctl(fd, CCCI_IOC_GET_MD_IMG_EXIST, &val) == 0 && val == 5U,
	      "CCCI_IOC_GET_MD_IMG_EXIST reads back 5");
	val = 0U;
	check(ioctl(fd, CCCI_IOC_SET_MD_IMG_EXIST, &val) == 0,
	      "CCCI_IOC_SET_MD_IMG_EXIST restores 0");

	val = 2U;
	check(ioctl(fd, CCCI_IOC_SET_MD_BOOT_MODE, &val) == 0,
	      "CCCI_IOC_SET_MD_BOOT_MODE sets 2");
	val = 0U;
	check(ioctl(fd, CCCI_IOC_GET_MD_BOOT_MODE, &val) == 0 && val == 2U,
	      "CCCI_IOC_GET_MD_BOOT_MODE reads back 2");
	val = 0U;
	check(ioctl(fd, CCCI_IOC_SET_MD_BOOT_MODE, &val) == 0,
	      "CCCI_IOC_SET_MD_BOOT_MODE restores 0");

	val = 1U;
	errno = 0;
	rc = ioctl(fd, CCCI_IOC_SMEM_TX_NOTIFY, &val);
	check(rc == -1 && errno == ENODEV,
	      "CCCI_IOC_SMEM_TX_NOTIFY returns -ENODEV offline");

	val = 0xdeadbeefU;
	errno = 0;
	rc = ioctl(fd, CCCI_IOC_SMEM_RX_POLL, &val);
	check(rc == -1 && errno == ENODEV && val == 0U,
	      "CCCI_IOC_SMEM_RX_POLL zeroes output and returns -ENODEV");

	memset(&ccb_cfg, 0, sizeof(ccb_cfg));
	errno = 0;
	rc = ioctl(fd, CCCI_IOC_GET_CCB_CONFIG, &ccb_cfg);
	check(rc == -1 && errno == ENODEV,
	      "CCCI_IOC_GET_CCB_CONFIG returns -ENODEV");

	memset(&ctrl_info, 0, sizeof(ctrl_info));
	errno = 0;
	rc = ioctl(fd, CCCI_IOC_CCB_CTRL_INFO, &ctrl_info);
	check(rc == -1 && errno == ENODEV,
	      "CCCI_IOC_CCB_CTRL_INFO returns -ENODEV");

	close(fd);
}

static void test_error_paths(void)
{
	int fd;
	unsigned int val = 0;
	void *p;

	printf("\n=== [4] EBADF / EINVAL / EFAULT error paths ===\n");
	errno = 0;
	check(ioctl(-1, CCCI_IOC_GET_MD_STATE, &val) == -1 && errno == EBADF,
	      "ioctl(-1) returns EBADF");

	fd = open("/dev/ccci_ioctl0", O_RDWR);
	check(fd >= 0, "open /dev/ccci_ioctl0 for error path tests");
	if (fd < 0)
		return;

	errno = 0;
	p = mmap(NULL, 0, PROT_READ, MAP_SHARED, fd, 0);
	check(p == MAP_FAILED && errno == EINVAL,
	      "mmap length=0 returns EINVAL");

	errno = 0;
	check(ioctl(fd, CCCI_IOC_GET_MD_STATE, NULL) == -1 && errno == EFAULT,
	      "GET_MD_STATE(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_GET_MD_PROTOCOL_TYPE, NULL) == -1 &&
	      errno == EFAULT, "GET_MD_PROTOCOL_TYPE(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SET_MD_IMG_EXIST, NULL) == -1 &&
	      errno == EFAULT, "SET_MD_IMG_EXIST(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SET_BOOT_DATA, NULL) == -1 &&
	      errno == EFAULT, "SET_BOOT_DATA(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SMEM_TX_NOTIFY, NULL) == -1 &&
	      errno == EFAULT, "SMEM_TX_NOTIFY(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_SMEM_RX_POLL, NULL) == -1 &&
	      errno == EFAULT, "SMEM_RX_POLL(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_GET_CCB_CONFIG, NULL) == -1 &&
	      errno == EFAULT, "GET_CCB_CONFIG(NULL) returns EFAULT");
	errno = 0;
	check(ioctl(fd, CCCI_IOC_CCB_CTRL_INFO, NULL) == -1 &&
	      errno == EFAULT, "CCB_CTRL_INFO(NULL) returns EFAULT");

	close(fd);
}

static void test_collisions_and_traps(void)
{
	int fd;
	char buf[8192];
	char dummy[16] = { 0 };
	char needle[128];

	printf("\n=== [5] Unhandled 'C' ioctls & ALSA/PDIC collision traps ===\n");
	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
	      "clear traps before collision test");

	fd = open("/dev/ccci_monitor", O_RDWR);
	check(fd >= 0, "open /dev/ccci_monitor for trap tests");
	if (fd < 0)
		return;

	errno = 0;
	check(ioctl(fd, CCCI_RAW_MD_RESET, 0) == -1 && errno == ENOTTY,
	      "CCCI_IOC_MD_RESET (unhandled _IO) returns ENOTTY");
	errno = 0;
	check(ioctl(fd, CCCI_RAW_DO_STOP_MD, 0) == -1 && errno == ENOTTY,
	      "CCCI_IOC_DO_STOP_MD (unhandled _IO) returns ENOTTY");
	errno = 0;
	check(ioctl(fd, CCCI_RAW_DO_START_MD, 0) == -1 && errno == ENOTTY,
	      "CCCI_IOC_DO_START_MD (unhandled _IO) returns ENOTTY");
	errno = 0;
	check(ioctl(fd, ALSA_COLLISION_E3, dummy) == -1 && errno == ENOTTY,
	      "ALSA collision 0xc00843e3 returns ENOTTY");
	errno = 0;
	check(ioctl(fd, ALSA_COLLISION_E4, dummy) == -1 && errno == ENOTTY,
	      "ALSA collision 0xc00843e4 returns ENOTTY");
	errno = 0;
	check(ioctl(fd, PDIC_COLLISION_00, dummy) == -1 && errno == ENOTTY,
	      "PDIC collision 0xc0104300 returns ENOTTY");

	close(fd);

	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps populated after unhandled ioctls");
	check(strstr(buf, "open\tccci\tccci_monitor") != NULL,
	      "open trap recorded for ccci_monitor");

	snprintf(needle, sizeof(needle),
		 "ioctl\tccci\tccci_monitor\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u",
		 ALSA_COLLISION_E3, _IOC_DIR(ALSA_COLLISION_E3),
		 _IOC_TYPE(ALSA_COLLISION_E3), _IOC_NR(ALSA_COLLISION_E3),
		 _IOC_SIZE(ALSA_COLLISION_E3));
	check(strstr(buf, needle) != NULL,
	      "ALSA 0xc00843e3 logged in /sys/kernel/mtk_shim/traps");

	snprintf(needle, sizeof(needle),
		 "ioctl\tccci\tccci_monitor\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u",
		 ALSA_COLLISION_E4, _IOC_DIR(ALSA_COLLISION_E4),
		 _IOC_TYPE(ALSA_COLLISION_E4), _IOC_NR(ALSA_COLLISION_E4),
		 _IOC_SIZE(ALSA_COLLISION_E4));
	check(strstr(buf, needle) != NULL,
	      "ALSA 0xc00843e4 logged in /sys/kernel/mtk_shim/traps");

	snprintf(needle, sizeof(needle),
		 "ioctl\tccci\tccci_monitor\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u",
		 PDIC_COLLISION_00, _IOC_DIR(PDIC_COLLISION_00),
		 _IOC_TYPE(PDIC_COLLISION_00), _IOC_NR(PDIC_COLLISION_00),
		 _IOC_SIZE(PDIC_COLLISION_00));
	check(strstr(buf, needle) != NULL,
	      "PDIC 0xc0104300 logged in /sys/kernel/mtk_shim/traps");

	snprintf(needle, sizeof(needle),
		 "ioctl\tccci\tccci_monitor\t0x%08lx",
		 (unsigned long)CCCI_RAW_DO_START_MD);
	check(strstr(buf, needle) != NULL,
	      "unhandled CCCI_IOC_DO_START_MD logged in traps");

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
	      "clear resets trap table after test");
}

int main(void)
{
	printf("=============================================\n");
	printf("  mtk_shim_ccci smoke test\n");
	printf("=============================================\n");
	if (access(SHIM_SYS_DIR "/version", F_OK) != 0) {
		printf("[FAIL] %s missing (is mtk_shim_core.ko loaded?)\n",
		       SHIM_SYS_DIR);
		return 1;
	}

	test_registration_and_sysfs();
	test_dev_open_close();
	test_all_ioctls();
	test_error_paths();
	test_collisions_and_traps();

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d\n", g_pass, g_fail);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
