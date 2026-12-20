// SPDX-License-Identifier: GPL-2.0-only
/*
 * Extensive userspace smoke test for mtk_shim_ged.ko.
 *
 * Tests:
 *   1. Compile-time ABI layout checks matching stock-4.14 arm64
 *   2. /dev/ged open/read/write/close and /sys/kernel/mtk_shim/subsystems
 *   3. All 23 GED_BRIDGE_IO_* ioctls with valid structs and output validation
 *   4. /proc/ged open/read and GED bridge ioctl dispatch (when present)
 *   5. Boundary cases (GE_ALLOC/GE_GET/GE_SET bounds, full-length strings,
 *      undersized/negative/oversized buffer sizes, invalid i32Size,
 *      full ioctl cmd encoded in ui32FunctionID)
 *   6. Fault/error paths (EFAULT on NULL pkg/pvParamIn/pvParamOut, EBADF)
 *   7. Magic-'g' collision isolation (FPSGO/M4U/Goodix/unknown return ENOTTY)
 *      and verification in /sys/kernel/mtk_shim/traps
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../ged_uapi_a22.h"

#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"
#define GED_DEV		"/dev/ged"
#define GED_PROC	"/proc/ged"

/* Non-GED magic-'g' commands from harness/slices/0x67.md */
#define COLLIDE_FPSGO_VSYNC		0x40286705U
#define COLLIDE_M4U_SEC_INIT		0x40046732U
#define COLLIDE_M4U_GZ_SEC_INIT		0x4004673cU
#define COLLIDE_GF_INIT			0x80016700U
#define COLLIDE_GED_UNKNOWN_NR		0xc02867ffU

_Static_assert(sizeof(struct ged_bridge_package) == 40, "ged_bridge_package size");
_Static_assert(offsetof(struct ged_bridge_package, pvParamIn) == 8, "pvParamIn off");
_Static_assert(offsetof(struct ged_bridge_package, pvParamOut) == 24, "pvParamOut off");
_Static_assert(sizeof(struct ged_dvfs_um_query_pack) == 72, "dvfs pack size");
_Static_assert(sizeof(struct ged_bridge_out_notify_vsync) == 80, "notify vsync out");
_Static_assert(sizeof(struct ged_bridge_in_logbufwrite) == 328, "logbufwrite in");
_Static_assert(sizeof(struct ged_bridge_in_gpu_timestamp) == 32, "gpu_timestamp in");
_Static_assert(sizeof(struct ged_bridge_in_gpu_tuner_status) == 128, "gpu_tuner in");
_Static_assert(_IOC_SIZE(GED_BRIDGE_IO_QUERY_INFO) == 40, "ioctl size");
_Static_assert(GED_BRIDGE_IO_LOG_BUF_GET == 0xc0286700U, "LOG_BUF_GET code");
_Static_assert(GED_BRIDGE_IO_GPU_TUNER_STATUS == 0xc028676aU, "GPU_TUNER code");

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

static int ged_call(int fd, unsigned int ioctl_cmd, unsigned int func_id,
		    void *in_buf, int in_sz, void *out_buf, int out_sz)
{
	struct ged_bridge_package pkg;

	memset(&pkg, 0, sizeof(pkg));
	pkg.ui32FunctionID = func_id;
	pkg.i32Size = (int32_t)sizeof(pkg);
	pkg.pvParamIn = (uint64_t)(uintptr_t)in_buf;
	pkg.i32InBufferSize = in_sz;
	pkg.pvParamOut = (uint64_t)(uintptr_t)out_buf;
	pkg.i32OutBufferSize = out_sz;
	errno = 0;
	return ioctl(fd, ioctl_cmd, &pkg);
}

static void test_dev_and_sysfs_basics(int fd)
{
	char buf[4096];
	ssize_t n;

	printf("\n=== [1] /dev/ged & subsystems basics ===\n");
	n = read(fd, buf, sizeof(buf) - 1);
	if (n >= 0)
		buf[n] = '\0';
	check(n > 0 && strstr(buf, "ged_shim=1") != NULL, "read /dev/ged status");

	errno = 0;
	check(write(fd, "x", 1) == -1 && errno == EINVAL,
	      "write /dev/ged returns EINVAL");

	if (read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf)) >= 0) {
		check(strstr(buf, "ged") != NULL, "subsystems lists ged");
		check(strstr(buf, "/dev/ged") != NULL, "subsystems lists /dev/ged");
	} else {
		skip("mtk_shim sysfs unavailable");
	}
}

static void test_all_bridge_ioctls(int fd, const char *label)
{
	int rc;

	printf("\n=== [2] All 23 GED bridge ioctls on %s ===\n", label);

	{
		struct ged_bridge_in_logbufget in;
		struct ged_bridge_out_logbufget out;

		memset(&in, 0, sizeof(in));
		memset(&out, 0, sizeof(out));
		strncpy(in.acName, "HWC", sizeof(in.acName) - 1);
		rc = ged_call(fd, GED_BRIDGE_IO_LOG_BUF_GET,
			      GED_BRIDGE_COMMAND_LOG_BUF_GET,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK && out.hLogBuf == 1,
		      "LOG_BUF_GET returns ok + handle 1");
	}

	{
		struct ged_bridge_in_logbufwrite in;
		struct ged_bridge_out_logbufwrite out;

		memset(&in, 'A', sizeof(in));
		in.hLogBuf = 1;
		in.attrs = 0;
		memset(&out, 0xff, sizeof(out));
		rc = ged_call(fd, GED_BRIDGE_IO_LOG_BUF_WRITE,
			      GED_BRIDGE_COMMAND_LOG_BUF_WRITE,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK,
		      "LOG_BUF_WRITE handles unterminated full buffer");
	}

	{
		struct ged_bridge_in_logbufreset in = { .hLogBuf = 1 };
		struct ged_bridge_out_logbufreset out = { .eError = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_LOG_BUF_RESET,
			      GED_BRIDGE_COMMAND_LOG_BUF_RESET,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "LOG_BUF_RESET ok");
	}

	{
		struct ged_bridge_in_boostgpufreq in = { .eGPUFreqLevel = 50 };
		struct ged_bridge_out_boostgpufreq out = { .eError = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_BOOST_GPU_FREQ,
			      GED_BRIDGE_COMMAND_BOOST_GPU_FREQ,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "BOOST_GPU_FREQ ok");
	}

	{
		struct ged_bridge_in_monitor3dfence in = { .fd = -1 };
		struct ged_bridge_out_monitor3dfence out = { .eError = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_MONITOR_3D_FENCE,
			      GED_BRIDGE_COMMAND_MONITOR_3D_FENCE,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "MONITOR_3D_FENCE ok");
	}

	{
		struct ged_bridge_in_query_info in;
		struct ged_bridge_out_query_info out;

		in.eType = GED_FPS;
		out.retrieve = 0;
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO,
			      GED_BRIDGE_COMMAND_QUERY_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.retrieve == 60, "QUERY_INFO(GED_FPS) == 60");

		in.eType = GED_IDLE;
		out.retrieve = 0;
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO,
			      GED_BRIDGE_IO_QUERY_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.retrieve == 100,
		      "QUERY_INFO(GED_IDLE) via full ioctl ID == 100");

		in.eType = GED_PRE_HALF_PERIOD;
		out.retrieve = 0;
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO,
			      GED_BRIDGE_COMMAND_QUERY_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.retrieve == 8333,
		      "QUERY_INFO(GED_PRE_HALF_PERIOD) == 8333");

		in.eType = 9999;
		out.retrieve = 0xdeadbeefULL;
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO,
			      GED_BRIDGE_COMMAND_QUERY_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.retrieve == 0,
		      "QUERY_INFO(unknown eType) == 0");
	}

	{
		struct ged_bridge_in_notify_vsync in = { .eType = GED_VSYNC_HW_EVENT };
		struct ged_bridge_out_notify_vsync out;

		memset(&out, 0, sizeof(out));
		rc = ged_call(fd, GED_BRIDGE_IO_NOTIFY_VSYNC,
			      GED_BRIDGE_COMMAND_NOTIFY_VSYNC,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK &&
		      out.sQueryData.ui32TargetPeriod_us == 16666,
		      "NOTIFY_VSYNC ok + 60Hz target period");
	}

	{
		struct ged_bridge_in_dvfs_probe in = { .pid = getpid() };
		struct ged_bridge_out_dvfs_probe out = { .eError = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_DVFS_PROBE,
			      GED_BRIDGE_COMMAND_DVFS_PROBE,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "DVFS_PROBE ok");
	}

	{
		struct ged_bridge_in_dvfs_um_return in;
		struct ged_bridge_out_dvfs_um_return out = { .eError = -1 };

		memset(&in, 0, sizeof(in));
		in.gpu_tar_freq = 500000;
		in.bFallback = 0;
		rc = ged_call(fd, GED_BRIDGE_IO_DVFS_UM_RETURN,
			      GED_BRIDGE_COMMAND_DVFS_UM_RETURN,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "DVFS_UM_RETURN ok");
	}

	{
		struct ged_bridge_in_event_notify in;
		struct ged_bridge_out_event_notify out = { .eError = -1 };

		memset(&in, 0, sizeof(in));
		in.eEvent = 3;
		in.bSwitch = 1;
		rc = ged_call(fd, GED_BRIDGE_IO_EVENT_NOTIFY,
			      GED_BRIDGE_COMMAND_EVENT_NOTIFY,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "EVENT_NOTIFY ok");
	}

	{
		struct ged_bridge_in_wait_hw_vsync in = { .tid = getpid() };
		struct ged_bridge_out_wait_hw_vsync out = { .eError = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_WAIT_HW_VSYNC,
			      GED_BRIDGE_COMMAND_WAIT_HW_VSYNC,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "WAIT_HW_VSYNC ok");
	}

	{
		struct ged_bridge_in_query_target_fps in;
		struct ged_bridge_out_query_target_fps out = { .fps = 0 };

		memset(&in, 0, sizeof(in));
		in.pid = getpid();
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_TARGET_FPS,
			      GED_BRIDGE_COMMAND_QUERY_TARGET_FPS,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.fps == 60, "QUERY_TARGET_FPS == 60");
	}

	{
		rc = ged_call(fd, GED_BRIDGE_IO_VSYNC_WAIT,
			      GED_BRIDGE_COMMAND_VSYNC_WAIT,
			      NULL, 0, NULL, 0);
		check(rc == 0, "VSYNC_WAIT zero-buf ok");
	}

	{
		struct ged_bridge_in_gpu_hint_to_cpu in = { .i32BridgeFD = fd, .tid = 1, .hint = 1 };
		struct ged_bridge_out_gpu_hint_to_cpu out = { .eError = -1, .boost_flag = 9, .boost_value = 9 };

		rc = ged_call(fd, GED_BRIDGE_IO_GPU_HINT_TO_CPU,
			      GED_BRIDGE_COMMAND_GPU_HINT_TO_CPU,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK &&
		      out.boost_flag == 0 && out.boost_value == 0,
		      "GPU_HINT_TO_CPU ok");
	}

	{
		struct ged_bridge_in_hint_force_mdp in = { .i32BridgeFD = fd, .hint = 1 };
		struct ged_bridge_out_hint_force_mdp out = { .eError = -1, .mdp_flag = -1 };

		rc = ged_call(fd, GED_BRIDGE_IO_HINT_FORCE_MDP,
			      GED_BRIDGE_COMMAND_HINT_FORCE_MDP,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK, "HINT_FORCE_MDP set=1");

		in.hint = -1;
		out.mdp_flag = 0;
		rc = ged_call(fd, GED_BRIDGE_IO_HINT_FORCE_MDP,
			      GED_BRIDGE_COMMAND_HINT_FORCE_MDP,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK && out.mdp_flag == 1,
		      "HINT_FORCE_MDP get == 1");

		in.hint = 0;
		ged_call(fd, GED_BRIDGE_IO_HINT_FORCE_MDP,
			 GED_BRIDGE_COMMAND_HINT_FORCE_MDP,
			 &in, sizeof(in), &out, sizeof(out));
	}

	{
		struct ged_bridge_in_query_dvfs_freq_pred in = { .pid = getpid(), .hint = 0 };
		struct ged_bridge_out_query_dvfs_freq_pred out;

		memset(&out, 0xff, sizeof(out));
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_DVFS_FREQ_PRED,
			      GED_BRIDGE_COMMAND_QUERY_DVFS_FREQ_PRED,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK &&
		      out.gpu_freq_cur == 0 && out.gpu_freq_max == 0,
		      "QUERY_DVFS_FREQ_PRED ok");
	}

	{
		struct ged_bridge_in_query_gpu_dvfs_info in = { .pid = getpid(), .hint = 0, .gift_ratio = 0 };
		struct ged_bridge_out_query_gpu_dvfs_info out;

		memset(&out, 0xff, sizeof(out));
		rc = ged_call(fd, GED_BRIDGE_IO_QUERY_GPU_DVFS_INFO,
			      GED_BRIDGE_COMMAND_QUERY_GPU_DVFS_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK && out.target_fps == 60,
		      "QUERY_GPU_DVFS_INFO ok + target_fps=60");
	}

	{
		unsigned char in_raw[sizeof(struct ged_bridge_in_ge_alloc) +
				     GED_GE_ALLOC_STRUCT_NUM * sizeof(uint32_t)];
		struct ged_bridge_in_ge_alloc *in = (void *)in_raw;
		struct ged_bridge_out_ge_alloc out;

		memset(in_raw, 0, sizeof(in_raw));
		in->region_num = GED_GE_ALLOC_STRUCT_NUM;
		out.ge_fd = 99;
		out.eError = GED_OK;
		rc = ged_call(fd, GED_BRIDGE_IO_GE_ALLOC,
			      GED_BRIDGE_COMMAND_GE_ALLOC,
			      in_raw, sizeof(in_raw), &out, sizeof(out));
		check(rc == 0 && out.ge_fd == -1 && out.eError == GED_ERROR_FAIL,
		      "GE_ALLOC valid returns ge_fd=-1 + GED_ERROR_FAIL");
	}

	{
		struct ged_bridge_in_ge_get in = { .ge_fd = 1, .region_id = 0, .uint32_offset = 0, .uint32_size = 2 };
		unsigned char out_raw[sizeof(struct ged_bridge_out_ge_get) + 8];
		struct ged_bridge_out_ge_get *out = (void *)out_raw;

		memset(out_raw, 0, sizeof(out_raw));
		rc = ged_call(fd, GED_BRIDGE_IO_GE_GET,
			      GED_BRIDGE_COMMAND_GE_GET,
			      &in, sizeof(in), out_raw, sizeof(out_raw));
		check(rc == 0 && out->eError == GED_ERROR_FAIL, "GE_GET valid returns GED_ERROR_FAIL");
	}

	{
		unsigned char in_raw[sizeof(struct ged_bridge_in_ge_set) + 8];
		struct ged_bridge_in_ge_set *in = (void *)in_raw;
		struct ged_bridge_out_ge_set out = { .eError = GED_OK };

		memset(in_raw, 0, sizeof(in_raw));
		in->ge_fd = 1;
		in->uint32_size = 2;
		rc = ged_call(fd, GED_BRIDGE_IO_GE_SET,
			      GED_BRIDGE_COMMAND_GE_SET,
			      in_raw, sizeof(in_raw), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_ERROR_FAIL, "GE_SET valid returns GED_ERROR_FAIL");
	}

	{
		struct ged_bridge_in_gpu_timestamp in;
		struct ged_bridge_out_gpu_timestamp out = { .eError = -1, .is_ged_kpi_enabled = 1 };

		memset(&in, 0, sizeof(in));
		in.pid = getpid();
		rc = ged_call(fd, GED_BRIDGE_IO_GPU_TIMESTAMP,
			      GED_BRIDGE_COMMAND_GPU_TIMESTAMP,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_OK && out.is_ged_kpi_enabled == 0,
		      "GPU_TIMESTAMP ok + kpi_enabled=0");
	}

	{
		struct ged_bridge_in_ge_info in = { .ge_fd = 1 };
		struct ged_bridge_out_ge_info out = { .unique_id = 123, .eError = GED_OK };

		rc = ged_call(fd, GED_BRIDGE_IO_GE_INFO,
			      GED_BRIDGE_COMMAND_GE_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.unique_id == 0 && out.eError == GED_ERROR_FAIL,
		      "GE_INFO returns GED_ERROR_FAIL");
	}

	{
		struct ged_bridge_in_gpu_tuner_status in;
		struct ged_bridge_out_gpu_tuner_status out = { .feature = 99 };

		memset(&in, 'T', sizeof(in));
		rc = ged_call(fd, GED_BRIDGE_IO_GPU_TUNER_STATUS,
			      GED_BRIDGE_COMMAND_GPU_TUNER_STATUS,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.feature == 0,
		      "GPU_TUNER_STATUS handles unterminated name");
	}
}

static void test_proc_ged(void)
{
	char buf[256];
	int pfd;

	printf("\n=== [3] /proc/ged check ===\n");
	if (access(GED_PROC, F_OK) != 0) {
		skip("/proc/ged absent (enable_proc_ged=0?)");
		return;
	}
	check(read_file(GED_PROC, buf, sizeof(buf)) > 0 &&
	      strstr(buf, "ged_shim=1") != NULL, "/proc/ged readable");

	pfd = open(GED_PROC, O_RDWR);
	if (pfd < 0)
		pfd = open(GED_PROC, O_RDONLY);
	check(pfd >= 0, "open /proc/ged");
	if (pfd < 0)
		return;

	{
		struct ged_bridge_in_query_info in = { .eType = GED_FPS };
		struct ged_bridge_out_query_info out = { .retrieve = 0 };
		int rc;

		rc = ged_call(pfd, GED_BRIDGE_IO_QUERY_INFO,
			      GED_BRIDGE_COMMAND_QUERY_INFO,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.retrieve == 60,
		      "/proc/ged QUERY_INFO(GED_FPS) == 60");
	}

	errno = 0;
	check(ioctl(pfd, COLLIDE_FPSGO_VSYNC, NULL) == -1 && errno == ENOTTY,
	      "/proc/ged rejects FPSGO_VSYNC collision with ENOTTY");
	close(pfd);
}

static void test_boundaries_and_faults(int fd)
{
	struct ged_bridge_in_query_info qin = { .eType = GED_FPS };
	struct ged_bridge_out_query_info qout = { .retrieve = 0 };
	struct ged_bridge_package bad_pkg;
	int rc;

	printf("\n=== [4] Boundary & fault checks ===\n");
	errno = 0;
	check(ioctl(-1, GED_BRIDGE_IO_QUERY_INFO, &bad_pkg) == -1 && errno == EBADF,
	      "ioctl(-1) returns EBADF");

	errno = 0;
	check(ioctl(fd, GED_BRIDGE_IO_QUERY_INFO, NULL) == -1 && errno == EFAULT,
	      "NULL pkg ptr returns EFAULT");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      NULL, sizeof(qin), &qout, sizeof(qout));
	check(rc == -1 && errno == EFAULT, "NULL pvParamIn returns EFAULT");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      &qin, sizeof(qin), NULL, sizeof(qout));
	check(rc == -1 && errno == EFAULT, "NULL pvParamOut returns EFAULT");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      &qin, 1, &qout, sizeof(qout));
	check(rc == -1 && errno == EINVAL, "undersized in buffer returns EINVAL");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      &qin, sizeof(qin), &qout, 1);
	check(rc == -1 && errno == EINVAL, "undersized out buffer returns EINVAL");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      &qin, -4, &qout, sizeof(qout));
	check(rc == -1 && errno == EINVAL, "negative in buffer size returns EINVAL");

	errno = 0;
	rc = ged_call(fd, GED_BRIDGE_IO_QUERY_INFO, GED_BRIDGE_COMMAND_QUERY_INFO,
		      &qin, 32768, &qout, sizeof(qout));
	check(rc == -1 && errno == EINVAL, "oversized in buffer returns EINVAL");

	memset(&bad_pkg, 0, sizeof(bad_pkg));
	bad_pkg.ui32FunctionID = GED_BRIDGE_COMMAND_QUERY_INFO;
	bad_pkg.i32Size = 12345;
	bad_pkg.pvParamIn = (uint64_t)(uintptr_t)&qin;
	bad_pkg.i32InBufferSize = sizeof(qin);
	bad_pkg.pvParamOut = (uint64_t)(uintptr_t)&qout;
	bad_pkg.i32OutBufferSize = sizeof(qout);
	errno = 0;
	check(ioctl(fd, GED_BRIDGE_IO_QUERY_INFO, &bad_pkg) == -1 && errno == EINVAL,
	      "invalid i32Size returns EINVAL");

	{
		struct ged_bridge_in_ge_alloc in = { .region_num = -1 };
		struct ged_bridge_out_ge_alloc out = { .ge_fd = 9, .eError = GED_OK };

		rc = ged_call(fd, GED_BRIDGE_IO_GE_ALLOC, GED_BRIDGE_COMMAND_GE_ALLOC,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.ge_fd == -1 &&
		      out.eError == GED_ERROR_INVALID_PARAMS,
		      "GE_ALLOC region_num=-1 returns INVALID_PARAMS");

		in.region_num = GED_GE_ALLOC_STRUCT_NUM + 1;
		rc = ged_call(fd, GED_BRIDGE_IO_GE_ALLOC, GED_BRIDGE_COMMAND_GE_ALLOC,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.ge_fd == -1 &&
		      out.eError == GED_ERROR_INVALID_PARAMS,
		      "GE_ALLOC region_num=19 returns INVALID_PARAMS");
	}

	{
		struct ged_bridge_in_ge_get in = { .ge_fd = 1, .region_id = 0, .uint32_offset = 0, .uint32_size = 999 };
		struct ged_bridge_out_ge_get out = { .eError = GED_OK };

		rc = ged_call(fd, GED_BRIDGE_IO_GE_GET, GED_BRIDGE_COMMAND_GE_GET,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_ERROR_INVALID_PARAMS,
		      "GE_GET oversized uint32_size returns INVALID_PARAMS");
	}

	{
		struct ged_bridge_in_ge_set in = { .ge_fd = 1, .region_id = 0, .uint32_offset = 0, .uint32_size = 999 };
		struct ged_bridge_out_ge_set out = { .eError = GED_OK };

		rc = ged_call(fd, GED_BRIDGE_IO_GE_SET, GED_BRIDGE_COMMAND_GE_SET,
			      &in, sizeof(in), &out, sizeof(out));
		check(rc == 0 && out.eError == GED_ERROR_INVALID_PARAMS,
		      "GE_SET oversized uint32_size returns INVALID_PARAMS");
	}
}

static void test_collisions_and_traps(int fd)
{
	char buf[8192];
	int have_sysfs = (access(SHIM_SYS_DIR "/clear", W_OK) == 0);
	unsigned int cmds[] = {
		COLLIDE_FPSGO_VSYNC,
		COLLIDE_M4U_SEC_INIT,
		COLLIDE_M4U_GZ_SEC_INIT,
		COLLIDE_GF_INIT,
		COLLIDE_GED_UNKNOWN_NR,
	};
	const char *hex[] = {
		"0x40286705",
		"0x40046732",
		"0x4004673c",
		"0x80016700",
		"0xc02867ff",
	};
	size_t i;

	printf("\n=== [5] Magic-'g' collisions & trap table ===\n");
	if (have_sysfs)
		check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
		      "clear traps before collision test");

	for (i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
		char name[64];

		errno = 0;
		snprintf(name, sizeof(name), "collision %s returns ENOTTY", hex[i]);
		check(ioctl(fd, cmds[i], 0) == -1 && errno == ENOTTY, name);
	}

	/* Ensure a valid GED ioctl does NOT pollute the trap table */
	{
		struct ged_bridge_in_query_info in = { .eType = GED_FPS };
		struct ged_bridge_out_query_info out = { .retrieve = 0 };

		ged_call(fd, GED_BRIDGE_IO_QUERY_INFO,
			 GED_BRIDGE_COMMAND_QUERY_INFO,
			 &in, sizeof(in), &out, sizeof(out));
	}

	if (!have_sysfs) {
		skip("mtk_shim trap sysfs unavailable");
		return;
	}

	check(read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf)) > 0,
	      "traps populated after collisions");
	for (i = 0; i < sizeof(hex) / sizeof(hex[0]); i++) {
		char name[64];

		snprintf(name, sizeof(name), "trap logged %s", hex[i]);
		check(strstr(buf, hex[i]) != NULL, name);
	}
	check(strstr(buf, "0xc0286705") == NULL,
	      "valid GED_BRIDGE_IO_QUERY_INFO not logged as trap");
}

int main(void)
{
	int fd;

	printf("=============================================\n");
	printf("  mtk_shim_ged smoke test\n");
	printf("=============================================\n");
	fd = open(GED_DEV, O_RDWR);
	if (fd < 0) {
		printf("[FAIL] cannot open %s (errno=%d: %s)\n",
		       GED_DEV, errno, strerror(errno));
		return 1;
	}

	test_dev_and_sysfs_basics(fd);
	test_all_bridge_ioctls(fd, GED_DEV);
	test_proc_ged();
	test_boundaries_and_faults(fd);
	test_collisions_and_traps(fd);

	close(fd);
	printf("\n=============================================\n");
	printf("  Summary: PASS=%d  FAIL=%d  SKIP=%d\n", g_pass, g_fail, g_skip);
	printf("=============================================\n");
	return g_fail == 0 ? 0 : 1;
}
