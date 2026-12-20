// SPDX-License-Identifier: GPL-2.0-only
/*
 * Userspace smoke test for mtk_shim_isp.ko.
 *
 * Tests:
 *   1. /sys/kernel/mtk_shim/subsystems lists isp and all 11 camera/ISP nodes
 *   2. open/close succeeds on every registered camera/ISP node
 *   3. Every implemented camera-isp, kd_camera_hw, CAM_CAL_DRV,
 *      camera_eeprom, MAINAF, camera-fdvt, and ccu ioctl behaves safely
 *   4. EFAULT, EBADF, invalid irq_type, and ENOTTY trap capture paths
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../isp_uapi_a22.h"

#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"

#define UNHANDLED_ISP_IOC	_IO(ISP_MAGIC, 0x7f)
#define UNHANDLED_DIP_IOC	_IO('p', 0x01)
#define UNHANDLED_DPE_IOC	_IO('d', 0x01)
#define UNHANDLED_SYSRAM_IOC	_IO('s', 0x01)
#define UNHANDLED_PIPEMGR_IOC	_IO('m', 0x01)
#define UNHANDLED_AF_IOC	_IOW(AF_MAGIC, 5, unsigned int)

static const char * const g_nodes[] = {
	"camera-isp",
	"kd_camera_hw",
	"CAM_CAL_DRV",
	"camera_eeprom",
	"MAINAF",
	"camera-dip",
	"camera-dpe",
	"camera-fdvt",
	"ccu",
	"camera-sysram",
	"camera-pipemgr",
};

#define NUM_NODES	(sizeof(g_nodes) / sizeof(g_nodes[0]))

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

static void test_subsystems_and_nodes(void)
{
	char buf[8192];
	char needle[128];
	char path[128];
	size_t i;
	int n, fd;

	printf("\n=== [1] subsystems registry & node open/close ===\n");
	n = read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf));
	check(n > 0 && strstr(buf, "isp") != NULL, "subsystems lists isp");

	for (i = 0; i < NUM_NODES; i++) {
		snprintf(needle, sizeof(needle), "dev /dev/%s isp", g_nodes[i]);
		check(strstr(buf, needle) != NULL, needle);

		snprintf(path, sizeof(path), "/dev/%s", g_nodes[i]);
		errno = 0;
		fd = open(path, O_RDWR);
		check(fd >= 0, path);
		if (fd >= 0)
			close(fd);
	}
}

static void test_camera_isp_ioctls(void)
{
	int fd, rc;
	unsigned int val;
	unsigned int req3[3];
	unsigned int flags2[2];
	unsigned int dma_err[ISP_CAM_DMA_MAX];
	unsigned int int_err[ISP_IRQ_TYPE_AMOUNT];
	struct isp_wait_irq_struct irq_info;
	size_t i;
	int all_zero;

	printf("\n=== [2] /dev/camera-isp ioctls ===\n");
	fd = open("/dev/camera-isp", O_RDWR);
	check(fd >= 0, "open /dev/camera-isp");
	if (fd < 0)
		return;

	val = 0;
	errno = 0;
	rc = ioctl(fd, ISP_RESET_BY_HWMODULE, &val);
	check(rc == -1 && errno == ENODEV, "ISP_RESET_BY_HWMODULE -> ENODEV");

	errno = 0;
	rc = ioctl(fd, ISP_RESET_BY_HWMODULE, (unsigned long)0);
	check(rc == -1 && errno == EFAULT, "ISP_RESET_BY_HWMODULE NULL -> EFAULT");

	val = 0x55;
	errno = 0;
	rc = ioctl(fd, ISP_DEBUG_FLAG, &val);
	check(rc == 0, "ISP_DEBUG_FLAG -> 0");

	errno = 0;
	rc = ioctl(fd, ISP_DEBUG_FLAG, (unsigned long)0);
	check(rc == -1 && errno == EFAULT, "ISP_DEBUG_FLAG NULL -> EFAULT");

	val = ISP_IRQ_TYPE_INT_CAM_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_GET_CUR_SOF, &val);
	check(rc == 0 && val == 0, "ISP_GET_CUR_SOF CAM_A -> 0");

	val = ISP_IRQ_TYPE_AMOUNT;
	errno = 0;
	rc = ioctl(fd, ISP_GET_CUR_SOF, &val);
	check(rc == -1 && errno == EFAULT, "ISP_GET_CUR_SOF bad type -> EFAULT");

	memset(dma_err, 0xaa, sizeof(dma_err));
	dma_err[0] = ISP_IRQ_TYPE_INT_CAM_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_GET_DMA_ERR, dma_err);
	all_zero = 1;
	for (i = 0; i < ISP_CAM_DMA_MAX; i++) {
		if (dma_err[i] != 0)
			all_zero = 0;
	}
	check(rc == 0 && all_zero, "ISP_GET_DMA_ERR -> zeroed 60B");

	memset(int_err, 0xbb, sizeof(int_err));
	errno = 0;
	rc = ioctl(fd, ISP_GET_INT_ERR, int_err);
	all_zero = 1;
	for (i = 0; i < ISP_IRQ_TYPE_AMOUNT; i++) {
		if (int_err[i] != 0)
			all_zero = 0;
	}
	check(rc == 0 && all_zero, "ISP_GET_INT_ERR -> zeroed 40B");

	errno = 0;
	rc = ioctl(fd, ISP_GET_INT_ERR, (unsigned long)0);
	check(rc == -1 && errno == EFAULT, "ISP_GET_INT_ERR NULL -> EFAULT");

	val = ISP_IRQ_TYPE_INT_CAM_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_GET_DROP_FRAME, &val);
	check(rc == 0 && val == 0, "ISP_GET_DROP_FRAME CAM_A -> 0");

	val = 1;
	errno = 0;
	rc = ioctl(fd, ISP_WAKELOCK_CTRL, &val);
	check(rc == 0, "ISP_WAKELOCK_CTRL -> 0");

	memset(&irq_info, 0, sizeof(irq_info));
	irq_info.Type = ISP_IRQ_TYPE_INT_CAM_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_FLUSH_IRQ_REQUEST, &irq_info);
	check(rc == 0, "ISP_FLUSH_IRQ_REQUEST -> 0");

	irq_info.Type = ISP_IRQ_TYPE_AMOUNT;
	errno = 0;
	rc = ioctl(fd, ISP_FLUSH_IRQ_REQUEST, &irq_info);
	check(rc == -1 && errno == EFAULT, "ISP_FLUSH_IRQ_REQUEST bad type -> EFAULT");

	memset(req3, 0, sizeof(req3));
	errno = 0;
	rc = ioctl(fd, ISP_GET_START_TIME, req3);
	check(rc == -1 && errno == ENODEV, "ISP_GET_START_TIME -> ENODEV");

	val = 1;
	errno = 0;
	rc = ioctl(fd, ISP_DFS_CTRL, &val);
	check(rc == -1 && errno == ENODEV, "ISP_DFS_CTRL -> ENODEV");

	memset(flags2, 0, sizeof(flags2));
	errno = 0;
	rc = ioctl(fd, ISP_VF_LOG, flags2);
	check(rc == 0, "ISP_VF_LOG -> 0");

	val = ISP_IRQ_TYPE_INT_CAM_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_GET_VSYNC_CNT, &val);
	check(rc == 0 && val == 0, "ISP_GET_VSYNC_CNT CAM_A -> 0");

	val = ISP_IRQ_TYPE_INT_DIP_A_ST;
	errno = 0;
	rc = ioctl(fd, ISP_GET_VSYNC_CNT, &val);
	check(rc == -1 && errno == EFAULT, "ISP_GET_VSYNC_CNT non-CAM -> EFAULT");

	val = 0;
	errno = 0;
	rc = ioctl(fd, ISP_RESET_VSYNC_CNT, &val);
	check(rc == 0, "ISP_RESET_VSYNC_CNT -> 0");

	val = 0;
	errno = 0;
	rc = ioctl(fd, ISP_SET_PM_QOS, &val);
	check(rc == 0, "ISP_SET_PM_QOS -> 0");

	close(fd);
}

static void test_aux_node_ioctls(void)
{
	struct acdk_sensor_mclk_struct mclk;
	struct stcam_cal_info_struct cal;
	struct staf_motor_name motor;
	struct fdvt_reg_io fdvt_reg;
	unsigned int fdvt_irq;
	int ccu_arg = 0;
	int fd, rc;

	printf("\n=== [3] auxiliary camera/ISP node ioctls ===\n");

	fd = open("/dev/kd_camera_hw", O_RDWR);
	check(fd >= 0, "open /dev/kd_camera_hw");
	if (fd >= 0) {
		memset(&mclk, 0, sizeof(mclk));
		errno = 0;
		rc = ioctl(fd, KDIMGSENSORIOC_X_SET_MCLK_PLL, &mclk);
		check(rc == -1 && errno == ENODEV, "SET_MCLK_PLL -> ENODEV");
		errno = 0;
		rc = ioctl(fd, KDIMGSENSORIOC_X_SET_MCLK_PLL, (unsigned long)0);
		check(rc == -1 && errno == EFAULT, "SET_MCLK_PLL NULL -> EFAULT");
		close(fd);
	}

	fd = open("/dev/CAM_CAL_DRV", O_RDWR);
	check(fd >= 0, "open /dev/CAM_CAL_DRV");
	if (fd >= 0) {
		memset(&cal, 0, sizeof(cal));
		errno = 0;
		rc = ioctl(fd, CAM_CALIOC_G_READ, &cal);
		check(rc == -1 && errno == ENODEV, "CAM_CAL_DRV G_READ -> ENODEV");
		errno = 0;
		rc = ioctl(fd, CAM_CALIOC_G_READ, (unsigned long)0);
		check(rc == -1 && errno == EFAULT, "CAM_CAL_DRV G_READ NULL -> EFAULT");
		close(fd);
	}

	fd = open("/dev/camera_eeprom", O_RDWR);
	check(fd >= 0, "open /dev/camera_eeprom");
	if (fd >= 0) {
		memset(&cal, 0, sizeof(cal));
		errno = 0;
		rc = ioctl(fd, CAM_CALIOC_G_READ, &cal);
		check(rc == -1 && errno == ENODEV, "camera_eeprom G_READ -> ENODEV");
		close(fd);
	}

	fd = open("/dev/MAINAF", O_RDWR);
	check(fd >= 0, "open /dev/MAINAF");
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, AFIOC_T_MOVETO, 512UL);
		check(rc == -1 && errno == ENODEV, "AFIOC_T_MOVETO -> ENODEV");
		memset(&motor, 0, sizeof(motor));
		errno = 0;
		rc = ioctl(fd, AFIOC_S_SETDRVNAME, &motor);
		check(rc == -1 && errno == ENODEV, "AFIOC_S_SETDRVNAME -> ENODEV");
		errno = 0;
		rc = ioctl(fd, AFIOC_S_SETDRVNAME, (unsigned long)0);
		check(rc == -1 && errno == EFAULT, "AFIOC_S_SETDRVNAME NULL -> EFAULT");
		close(fd);
	}

	fd = open("/dev/camera-fdvt", O_RDWR);
	check(fd >= 0, "open /dev/camera-fdvt");
	if (fd >= 0) {
		fdvt_irq = 0xdeadbeefU;
		errno = 0;
		rc = ioctl(fd, FDVT_IOC_G_WAITIRQ, &fdvt_irq);
		check(rc == -1 && errno == ENODEV && fdvt_irq == 0,
		      "FDVT_IOC_G_WAITIRQ -> ENODEV (zeroed)");
		errno = 0;
		rc = ioctl(fd, FDVT_IOC_G_WAITIRQ, (unsigned long)0);
		check(rc == -1 && errno == EFAULT, "FDVT_IOC_G_WAITIRQ NULL -> EFAULT");
		memset(&fdvt_reg, 0, sizeof(fdvt_reg));
		errno = 0;
		rc = ioctl(fd, FDVT_IOC_G_READ_FDREG_CMD, &fdvt_reg);
		check(rc == -1 && errno == ENODEV, "FDVT_IOC_G_READ_FDREG_CMD -> ENODEV");
		close(fd);
	}

	fd = open("/dev/ccu", O_RDWR);
	check(fd >= 0, "open /dev/ccu");
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, CCU_IOCTL_DEQUE_COMMAND, &ccu_arg);
		check(rc == -1 && errno == ENODEV, "CCU_IOCTL_DEQUE_COMMAND -> ENODEV");
		errno = 0;
		rc = ioctl(fd, CCU_IOCTL_DEQUE_COMMAND, (unsigned long)0);
		check(rc == -1 && errno == EFAULT, "CCU_IOCTL_DEQUE_COMMAND NULL -> EFAULT");
		close(fd);
	}
}

static void test_traps_and_errors(void)
{
	char buf[8192];
	int fd, rc;

	printf("\n=== [4] EBADF, ENOTTY & /sys/kernel/mtk_shim/traps ===\n");
	errno = 0;
	check(ioctl(-1, ISP_RESET_VSYNC_CNT, 0) == -1 && errno == EBADF,
	      "ioctl(-1) -> EBADF");

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "clear traps");

	fd = open("/dev/camera-isp", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_ISP_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "camera-isp unhandled -> ENOTTY");
		close(fd);
	}

	fd = open("/dev/camera-dip", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_DIP_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "camera-dip unhandled -> ENOTTY");
		close(fd);
	}

	fd = open("/dev/camera-dpe", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_DPE_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "camera-dpe unhandled -> ENOTTY");
		close(fd);
	}

	fd = open("/dev/camera-sysram", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_SYSRAM_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "camera-sysram unhandled -> ENOTTY");
		close(fd);
	}

	fd = open("/dev/camera-pipemgr", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_PIPEMGR_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "camera-pipemgr unhandled -> ENOTTY");
		close(fd);
	}

	fd = open("/dev/MAINAF", O_RDWR);
	if (fd >= 0) {
		errno = 0;
		rc = ioctl(fd, UNHANDLED_AF_IOC, 0);
		check(rc == -1 && errno == ENOTTY, "MAINAF unhandled -> ENOTTY");
		close(fd);
	}

	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps populated");
	check(strstr(buf, "isp\tcamera-isp") != NULL, "camera-isp trap recorded");
	check(strstr(buf, "isp\tcamera-dip") != NULL, "camera-dip trap recorded");
	check(strstr(buf, "isp\tcamera-dpe") != NULL, "camera-dpe trap recorded");
	check(strstr(buf, "isp\tcamera-sysram") != NULL, "camera-sysram trap recorded");
	check(strstr(buf, "isp\tcamera-pipemgr") != NULL, "camera-pipemgr trap recorded");
	check(strstr(buf, "isp\tMAINAF") != NULL, "MAINAF trap recorded");
}

int main(void)
{
	printf("=============================================\n");
	printf("  mtk_shim_isp smoke test\n");
	printf("=============================================\n");
	if (access(SHIM_SYS_DIR "/version", F_OK) != 0) {
		printf("[FAIL] %s missing (is mtk_shim_core.ko loaded?)\n",
		       SHIM_SYS_DIR);
		return 1;
	}

	test_subsystems_and_nodes();
	test_camera_isp_ioctls();
	test_aux_node_ioctls();
	test_traps_and_errors();

	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d\n", g_pass, g_fail);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
