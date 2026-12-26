/* SPDX-License-Identifier: GPL-2.0 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define WMT_IOC_MAGIC			0xa0
#define WMT_IOCTL_GET_CHIP_INFO		_IOR(WMT_IOC_MAGIC, 12, int)
#define WMT_IOCTL_WMT_CFG_NAME		_IOWR(WMT_IOC_MAGIC, 21, char *)
#define WMT_IOCTL_WMT_QUERY_CHIPID	_IOR(WMT_IOC_MAGIC, 22, int)
#define WMT_IOCTL_GET_EMI_PHY_SIZE	_IOR(WMT_IOC_MAGIC, 33, unsigned int)
#define WMT_IOCTL_INVALID_CMD		_IO(WMT_IOC_MAGIC, 0xfe)

_Static_assert(WMT_IOCTL_GET_CHIP_INFO == 0x8004a00cU,
	       "WMT_IOCTL_GET_CHIP_INFO mismatch");
_Static_assert(WMT_IOCTL_WMT_QUERY_CHIPID == 0x8004a016U,
	       "WMT_IOCTL_WMT_QUERY_CHIPID mismatch");
_Static_assert(WMT_IOCTL_GET_EMI_PHY_SIZE == 0x8004a021U,
	       "WMT_IOCTL_GET_EMI_PHY_SIZE mismatch");

static int failures;

static void check(int cond, const char *name)
{
	if (cond) {
		printf("[PASS] %s\n", name);
	} else {
		printf("[FAIL] %s (errno=%d: %s)\n",
		       name, errno, strerror(errno));
		failures++;
	}
}

static void check_ebadf(void)
{
	errno = 0;
	check(ioctl(-1, WMT_IOCTL_GET_CHIP_INFO, 0UL) == -1 && errno == EBADF,
	      "ioctl(-1, WMT_IOCTL_GET_CHIP_INFO) -> EBADF");
}

static void check_node_exists(const char *path)
{
	struct stat st;
	char msg[128];

	errno = 0;
	snprintf(msg, sizeof(msg), "stat(%s)", path);
	check(stat(path, &st) == 0 && S_ISCHR(st.st_mode), msg);
}

static void test_wmtdetect(void)
{
	int fd;
	int ret;

	errno = 0;
	fd = open("/dev/wmtdetect", O_RDWR);
	check(fd >= 0, "open(/dev/wmtdetect)");
	if (fd < 0)
		return;

	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_INVALID_CMD, 0UL);
	if (ret == 0)
		printf("[INFO] /dev/wmtdetect unknown ioctl returned 0 (stock wmt_detect default)\n");
	else
		check(errno == ENOTTY || errno == EINVAL || errno == EFAULT || errno == ENOEXEC,
		      "/dev/wmtdetect unknown ioctl rejected");

	close(fd);
}

static void test_stpwmt(void)
{
	struct stat st;
	int fd;
	int ret;

	if (stat("/dev/stpwmt", &st) != 0) {
		printf("[SKIP] /dev/stpwmt absent (created after wmt_loader initializes chip ID via /dev/wmtdetect)\n");
		return;
	}

	errno = 0;
	fd = open("/dev/stpwmt", O_RDWR);
	check(fd >= 0, "open(/dev/stpwmt)");
	if (fd < 0)
		return;

	/*
	 * Stock MTK WMT_IOCTL_GET_CHIP_INFO takes integer selector 0..4 by
	 * value (0=CHIPID, 1=HWVER, 2=FWVER, 3=IPVER, 4=CHIP_TYPE).
	 */
	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_GET_CHIP_INFO, 0UL);
	printf("[INFO] WMT_IOCTL_GET_CHIP_INFO(0) ret=%d errno=%d\n",
	       ret, errno);

	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_WMT_QUERY_CHIPID, 0UL);
	printf("[INFO] WMT_IOCTL_WMT_QUERY_CHIPID ret=%d errno=%d\n",
	       ret, errno);

	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_GET_EMI_PHY_SIZE, 0UL);
	printf("[INFO] WMT_IOCTL_GET_EMI_PHY_SIZE ret=%d errno=%d\n",
	       ret, errno);

	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_WMT_CFG_NAME, (void *)0x1UL);
	check(ret == -1 && errno == EFAULT,
	      "/dev/stpwmt WMT_IOCTL_WMT_CFG_NAME(0x1) -> EFAULT");

	errno = 0;
	ret = ioctl(fd, WMT_IOCTL_INVALID_CMD, 0UL);
	check(ret == -1 && (errno == ENOTTY || errno == EINVAL),
	      "/dev/stpwmt unknown ioctl -> ENOTTY/EINVAL");

	close(fd);
}

int main(void)
{
	check_ebadf();
	check_node_exists("/dev/wmtdetect");
	if (access("/dev/stpwmt", F_OK) == 0)
		check_node_exists("/dev/stpwmt");
	else
		printf("[SKIP] /dev/stpwmt absent before wmt_loader\n");
	if (access("/dev/fw_log_wmt", F_OK) == 0)
		check_node_exists("/dev/fw_log_wmt");
	else
		printf("[SKIP] /dev/fw_log_wmt absent before wmt_loader\n");
	test_wmtdetect();
	test_stpwmt();

	printf("test_wmt done: failures=%d\n", failures);
	return failures ? 1 : 0;
}
