/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Userspace smoke test for MT6768 connfem.ko on Linux 7.4-rc6.
 *
 * Checks:
 *   1. Compile-time ABI assertions for all CFM_IOC_* structs and commands
 *   2. /sys/module/connfem parameters and /sys/class/connfem/connfem entries
 *   3. /dev/connfem open/close, EBADF on invalid fd
 *   4. Unknown ioctl error path (EOPNOTSUPP / ENOTTY)
 *   5. NULL and bad-address pointer error paths (EINVAL / EFAULT)
 *   6. Valid CFM_IOC_IS_AVAILABLE, stat/info/hw_name, and read() calls
 *      (handles both probed DT/cfg context and unprobed no-context state)
 *   7. Invalid subsys boundary check on CFM_IOC_EPA_FN_STAT
 *
 * Exit code: 0 if all executed checks pass (missing module skips unless
 * --require is given), non-zero on failure.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONNFEM_DEV_PATH	"/dev/connfem"
#define CONNFEM_SYS_MOD		"/sys/module/connfem"
#define CONNFEM_SYS_PARAMS	CONNFEM_SYS_MOD "/parameters"
#define CONNFEM_SYS_CLASS	"/sys/class/connfem/connfem"

#define CONNFEM_PART_NAME_SIZE	64
#define CONNFEM_HW_NAME_SIZE	64
#define CONNFEM_PORT_NUM	2

enum connfem_type {
	CONNFEM_TYPE_NONE = 0,
	CONNFEM_TYPE_EPAELNA = 1,
	CONNFEM_TYPE_SKU = 2,
	CONNFEM_TYPE_NUM
};

enum connfem_subsys {
	CONNFEM_SUBSYS_NONE = 0,
	CONNFEM_SUBSYS_WIFI = 1,
	CONNFEM_SUBSYS_BT = 2,
	CONNFEM_SUBSYS_NUM
};

struct connfem_part {
	unsigned char vid;
	unsigned char pid;
};

struct cfm_ioc_is_available {
	enum connfem_type fem_type;
	enum connfem_subsys subsys;
	bool is_available;
};

struct cfm_ioc_epa_fn_stat {
	enum connfem_subsys subsys;
	unsigned int cnt;
	unsigned int entry_sz;
};

struct cfm_ioc_epa_fn {
	enum connfem_subsys subsys;
	uint64_t names;
};

struct cfm_ioc_epa_info {
	unsigned int id;
	struct connfem_part part[CONNFEM_PORT_NUM];
	char part_name[CONNFEM_PORT_NUM][CONNFEM_PART_NAME_SIZE];
};

struct cfm_ioc_epa_flags_stat {
	enum connfem_subsys subsys;
	unsigned int cnt;
	unsigned int entry_sz;
};

struct cfm_ioc_epa_flags {
	enum connfem_subsys subsys;
	uint64_t pairs;
};

struct cfm_ioc_sku_hw_name {
	unsigned int len;
	char name[CONNFEM_HW_NAME_SIZE];
};

#define CFM_IOC_MAGIC		0xCF
#define CFM_IOC_IS_AVAILABLE	_IOR(CFM_IOC_MAGIC, 0x00, struct cfm_ioc_is_available)
#define CFM_IOC_EPA_FN_STAT	_IOR(CFM_IOC_MAGIC, 0x01, struct cfm_ioc_epa_fn_stat)
#define CFM_IOC_EPA_FN		_IOR(CFM_IOC_MAGIC, 0x02, struct cfm_ioc_epa_fn)
#define CFM_IOC_EPA_INFO	_IOR(CFM_IOC_MAGIC, 0x03, struct cfm_ioc_epa_info)
#define CFM_IOC_EPA_FLAGS_STAT	_IOR(CFM_IOC_MAGIC, 0x04, struct cfm_ioc_epa_flags_stat)
#define CFM_IOC_EPA_FLAGS	_IOR(CFM_IOC_MAGIC, 0x05, struct cfm_ioc_epa_flags)
#define CFM_IOC_SKU_HW_NAME	_IOR(CFM_IOC_MAGIC, 0x06, struct cfm_ioc_sku_hw_name)
#define CFM_IOC_UNKNOWN_SAME	_IO(CFM_IOC_MAGIC, 0x7F)
#define CFM_IOC_UNKNOWN_OTHER	_IO('Q', 0x01)

_Static_assert(sizeof(struct connfem_part) == 2,
	       "connfem_part size mismatch");
_Static_assert(sizeof(struct cfm_ioc_is_available) == 12,
	       "cfm_ioc_is_available size mismatch");
_Static_assert(sizeof(struct cfm_ioc_epa_fn_stat) == 12,
	       "cfm_ioc_epa_fn_stat size mismatch");
_Static_assert(sizeof(struct cfm_ioc_epa_fn) == 16,
	       "cfm_ioc_epa_fn size mismatch");
_Static_assert(sizeof(struct cfm_ioc_epa_info) == 136,
	       "cfm_ioc_epa_info size mismatch");
_Static_assert(sizeof(struct cfm_ioc_epa_flags_stat) == 12,
	       "cfm_ioc_epa_flags_stat size mismatch");
_Static_assert(sizeof(struct cfm_ioc_epa_flags) == 16,
	       "cfm_ioc_epa_flags size mismatch");
_Static_assert(sizeof(struct cfm_ioc_sku_hw_name) == 68,
	       "cfm_ioc_sku_hw_name size mismatch");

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
	int fd;
	ssize_t n;

	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		n--;
	buf[n] = '\0';
	return (int)n;
}

static void test_ebadf_paths(void)
{
	struct cfm_ioc_is_available avail;
	char buf[32];
	int ret;

	printf("\n=== [1] EBADF error paths ===\n");
	memset(&avail, 0, sizeof(avail));
	errno = 0;
	ret = ioctl(-1, CFM_IOC_IS_AVAILABLE, &avail);
	check(ret == -1 && errno == EBADF, "ioctl(-1, CFM_IOC_IS_AVAILABLE) -> EBADF");

	errno = 0;
	ret = (int)read(-1, buf, sizeof(buf));
	check(ret == -1 && errno == EBADF, "read(-1) -> EBADF");
}

static void test_sysfs_entries(int require)
{
	static const char *const params[] = {
		"connfem_major",
		"epa_elna_hwid",
		"hwid",
		"config_file",
		"hw_name",
	};
	struct stat st;
	char buf[128];
	size_t i;

	printf("\n=== [2] sysfs entries ===\n");
	if (stat(CONNFEM_SYS_MOD, &st) != 0) {
		if (require)
			check(0, CONNFEM_SYS_MOD " exists");
		else
			skip(CONNFEM_SYS_MOD " not present (module not loaded)");
		return;
	}
	check(S_ISDIR(st.st_mode), CONNFEM_SYS_MOD " is a directory");

	if (stat(CONNFEM_SYS_CLASS, &st) == 0) {
		check(1, CONNFEM_SYS_CLASS " exists");
		if (read_text_file(CONNFEM_SYS_CLASS "/dev", buf, sizeof(buf)) >= 0) {
			printf("  [INFO] class dev = %s\n", buf);
			check(strchr(buf, ':') != NULL, "class dev formatted major:minor");
		} else {
			skip(CONNFEM_SYS_CLASS "/dev unreadable");
		}
	} else {
		check(0, CONNFEM_SYS_CLASS " exists");
	}

	for (i = 0; i < sizeof(params) / sizeof(params[0]); i++) {
		char path[256];

		snprintf(path, sizeof(path), "%s/%s", CONNFEM_SYS_PARAMS, params[i]);
		if (read_text_file(path, buf, sizeof(buf)) >= 0) {
			printf("  [INFO] param %s = '%s'\n", params[i], buf);
			check(1, path);
		} else {
			check(0, path);
		}
	}
}

static void test_dev_connfem(int require)
{
	struct cfm_ioc_is_available avail;
	struct cfm_ioc_epa_fn_stat fn_stat;
	struct cfm_ioc_epa_flags_stat flags_stat;
	struct cfm_ioc_epa_info info;
	struct cfm_ioc_sku_hw_name hw;
	struct stat st;
	char buf[64];
	int fd;
	int ret;
	ssize_t n;

	printf("\n=== [3] /dev/connfem device & ioctl paths ===\n");
	if (stat(CONNFEM_DEV_PATH, &st) != 0) {
		if (require)
			check(0, CONNFEM_DEV_PATH " exists");
		else
			skip(CONNFEM_DEV_PATH " not present (module not loaded)");
		return;
	}
	check(S_ISCHR(st.st_mode), CONNFEM_DEV_PATH " is char device");

	fd = open(CONNFEM_DEV_PATH, O_RDWR);
	if (fd < 0)
		fd = open(CONNFEM_DEV_PATH, O_RDONLY);
	check(fd >= 0, "open(" CONNFEM_DEV_PATH ")");
	if (fd < 0)
		return;

	errno = 0;
	ret = ioctl(fd, CFM_IOC_UNKNOWN_SAME, 0);
	check(ret == -1 && (errno == EOPNOTSUPP || errno == ENOTTY),
	      "unknown CFM magic ioctl -> EOPNOTSUPP/ENOTTY");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_UNKNOWN_OTHER, 0);
	check(ret == -1 && (errno == EOPNOTSUPP || errno == ENOTTY),
	      "unknown foreign ioctl -> EOPNOTSUPP/ENOTTY");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_IS_AVAILABLE, NULL);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_IS_AVAILABLE(NULL) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_IS_AVAILABLE, (void *)0x1);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_IS_AVAILABLE(0x1) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_FN_STAT, NULL);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_EPA_FN_STAT(NULL) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_INFO, NULL);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_EPA_INFO(NULL) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_FLAGS_STAT, NULL);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_EPA_FLAGS_STAT(NULL) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_SKU_HW_NAME, NULL);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT),
	      "CFM_IOC_SKU_HW_NAME(NULL) -> EINVAL/EFAULT");

	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_INFO, (void *)0x1);
	check(ret == -1 && (errno == EINVAL || errno == EFAULT || errno == EOPNOTSUPP),
	      "CFM_IOC_EPA_INFO(0x1) -> EINVAL/EFAULT/EOPNOTSUPP");

	memset(&avail, 0, sizeof(avail));
	avail.fem_type = CONNFEM_TYPE_EPAELNA;
	avail.subsys = CONNFEM_SUBSYS_WIFI;
	errno = 0;
	ret = ioctl(fd, CFM_IOC_IS_AVAILABLE, &avail);
	check(ret == 0, "CFM_IOC_IS_AVAILABLE(EPAELNA, WIFI) succeeds");
	printf("  [INFO] EPAELNA/WIFI available = %d\n", avail.is_available);

	memset(&avail, 0, sizeof(avail));
	avail.fem_type = CONNFEM_TYPE_SKU;
	avail.subsys = CONNFEM_SUBSYS_BT;
	errno = 0;
	ret = ioctl(fd, CFM_IOC_IS_AVAILABLE, &avail);
	check(ret == 0, "CFM_IOC_IS_AVAILABLE(SKU, BT) succeeds");
	printf("  [INFO] SKU/BT available = %d\n", avail.is_available);

	memset(&fn_stat, 0, sizeof(fn_stat));
	fn_stat.subsys = CONNFEM_SUBSYS_NUM;
	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_FN_STAT, &fn_stat);
	check(ret == -1 && errno == EINVAL,
	      "CFM_IOC_EPA_FN_STAT(invalid subsys) -> EINVAL");

	memset(&fn_stat, 0, sizeof(fn_stat));
	fn_stat.subsys = CONNFEM_SUBSYS_WIFI;
	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_FN_STAT, &fn_stat);
	check(ret == 0 || (ret == -1 && (errno == EOPNOTSUPP || errno == EINVAL)),
	      "CFM_IOC_EPA_FN_STAT(WIFI) clean result");

	memset(&flags_stat, 0, sizeof(flags_stat));
	flags_stat.subsys = CONNFEM_SUBSYS_WIFI;
	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_FLAGS_STAT, &flags_stat);
	check(ret == 0 || (ret == -1 && (errno == EOPNOTSUPP || errno == EINVAL)),
	      "CFM_IOC_EPA_FLAGS_STAT(WIFI) clean result");

	memset(&info, 0, sizeof(info));
	errno = 0;
	ret = ioctl(fd, CFM_IOC_EPA_INFO, &info);
	check(ret == 0 || (ret == -1 && (errno == EOPNOTSUPP || errno == EINVAL)),
	      "CFM_IOC_EPA_INFO clean result");

	memset(&hw, 0, sizeof(hw));
	errno = 0;
	ret = ioctl(fd, CFM_IOC_SKU_HW_NAME, &hw);
	check(ret == 0 || (ret == -1 && errno == EOPNOTSUPP),
	      "CFM_IOC_SKU_HW_NAME clean result");

	errno = 0;
	n = read(fd, buf, sizeof(buf));
	check(n >= 0 || (n == -1 && errno == EINVAL),
	      "read(/dev/connfem) clean result");

	check(close(fd) == 0, "close(" CONNFEM_DEV_PATH ")");
}

int main(int argc, char **argv)
{
	int require = 0;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--require") == 0)
			require = 1;
	}

	printf("test_connfem: CFM_IOC_IS_AVAILABLE=0x%lx CFM_IOC_EPA_INFO=0x%lx "
	       "CFM_IOC_SKU_HW_NAME=0x%lx\n",
	       (unsigned long)CFM_IOC_IS_AVAILABLE,
	       (unsigned long)CFM_IOC_EPA_INFO,
	       (unsigned long)CFM_IOC_SKU_HW_NAME);

	test_ebadf_paths();
	test_sysfs_entries(require);
	test_dev_connfem(require);

	printf("\nSummary: pass=%d fail=%d skip=%d\n", g_pass, g_fail, g_skip);
	return g_fail == 0 ? 0 : 1;
}
