// SPDX-License-Identifier: GPL-2.0-only
/*
 * Userspace smoke test for mtk_shim_disp.ko (/dev/mtk_disp_mgr).
 *
 * Covers:
 *   1. /sys/kernel/mtk_shim/subsystems registration check
 *   2. Exact stock-4.14 ioctl command code _Static_asserts (slice 0x4f.md)
 *   3. Session create/refcount/destroy/close-cleanup lifecycle & error paths
 *   4. Every implemented DISP_IOCTL_* (201..231) + MTKFB_SET_AOD_POWER_MODE
 *   5. Realistic 720x1600@60 panel query validation
 *   6. EBADF, EFAULT, EINVAL, EPERM, ENOTTY error paths
 *   7. Unrelated 'O' collision trap rejection & /sys/kernel/mtk_shim/traps check
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "disp_uapi_a22.h"

#define DISP_DEV	"/dev/mtk_disp_mgr"
#define SHIM_SYS_DIR	"/sys/kernel/mtk_shim"

/* Unrelated 'O' collisions from slice 0x4f.md that must be trapped */
#define COLLIDE_MMDVFS_CMD	0x402c4f58U
#define COLLIDE_SMI_BWC_SET	0xc00c4f1cU
#define COLLIDE_SMI_BWC_GET	0xc0384f1dU
#define COLLIDE_MTKFB_OVL	0x40804f00U
#define COLLIDE_META_RESTORE	0x40084f65U
#define COLLIDE_FACTORY_TEST	0x80084f19U
#define UNKNOWN_CMD_Q		_IO('Q', 0x55)

_Static_assert(DISP_IOCTL_CREATE_SESSION == 0x40244fc9U, "cmd 201");
_Static_assert(DISP_IOCTL_DESTROY_SESSION == 0x40244fcaU, "cmd 202");
_Static_assert(DISP_IOCTL_TRIGGER_SESSION == 0x40244fcbU, "cmd 203");
_Static_assert(DISP_IOCTL_PREPARE_INPUT_BUFFER == 0x40244fccU, "cmd 204");
_Static_assert(DISP_IOCTL_PREPARE_OUTPUT_BUFFER == 0x40244fcdU, "cmd 205");
_Static_assert(DISP_IOCTL_SET_INPUT_BUFFER == 0x46c04fceU, "cmd 206");
_Static_assert(DISP_IOCTL_SET_OUTPUT_BUFFER == 0x40584fcfU, "cmd 207");
_Static_assert(DISP_IOCTL_GET_SESSION_INFO == 0x40544fd0U, "cmd 208");
_Static_assert(DISP_IOCTL_SET_SESSION_MODE == 0x40244fd1U, "cmd 209");
_Static_assert(DISP_IOCTL_WAIT_FOR_VSYNC == 0x40184fd5U, "cmd 213");
_Static_assert(DISP_IOCTL_GET_PRESENT_FENCE == 0x400c4fd9U, "cmd 217");
_Static_assert(DISP_IOCTL_GET_DISPLAY_CAPS == 0x409c4fdbU, "cmd 219");
_Static_assert(DISP_IOCTL_FRAME_CONFIG == 0x40584fddU, "cmd 221");
_Static_assert(DISP_IOCTL_QUERY_VALID_LAYER == 0x40484fdeU, "cmd 222");
_Static_assert(DISP_IOCTL_WAIT_ALL_JOBS_DONE == 0x40044fe0U, "cmd 224");
_Static_assert(DISP_IOCTL_WAIT_DISP_SELF_REFRESH == 0x40044fe3U, "cmd 227");
_Static_assert(DISP_IOCTL_GET_MULTI_CONFIGS == 0x80244fe7U, "cmd 231");
_Static_assert(MTKFB_SET_AOD_POWER_MODE == 0x40044f1cU, "cmd AOD 28");

static int g_pass;
static int g_fail;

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

static void test_subsys_and_clear(void)
{
	char buf[4096];
	int n;

	printf("\n=== [1] Subsystem registration ===\n");
	n = read_file(SHIM_SYS_DIR "/subsystems", buf, sizeof(buf));
	check(n > 0 && strstr(buf, "disp") != NULL, "subsystems lists disp");
	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0, "traps cleared");
}

static void test_session_lifecycle(void)
{
	struct disp_session_config cfg;
	int fd1, fd2, ret;
	unsigned int sid;

	printf("\n=== [2] Session lifecycle & refcounting ===\n");
	fd1 = open(DISP_DEV, O_RDWR);
	fd2 = open(DISP_DEV, O_RDWR);
	check(fd1 >= 0 && fd2 >= 0, "open /dev/mtk_disp_mgr x2");
	if (fd1 < 0 || fd2 < 0) {
		if (fd1 >= 0)
			close(fd1);
		if (fd2 >= 0)
			close(fd2);
		return;
	}

	memset(&cfg, 0, sizeof(cfg));
	cfg.type = (enum DISP_SESSION_TYPE)99;
	errno = 0;
	ret = ioctl(fd1, DISP_IOCTL_CREATE_SESSION, &cfg);
	check(ret < 0 && errno == EINVAL, "CREATE bad type -> EINVAL");

	memset(&cfg, 0, sizeof(cfg));
	cfg.type = DISP_SESSION_PRIMARY;
	cfg.device_id = 0x100;
	errno = 0;
	ret = ioctl(fd1, DISP_IOCTL_CREATE_SESSION, &cfg);
	check(ret < 0 && errno == EINVAL, "CREATE bad device_id -> EINVAL");

	memset(&cfg, 0, sizeof(cfg));
	cfg.type = DISP_SESSION_PRIMARY;
	cfg.device_id = 0;
	cfg.mode = (enum DISP_MODE)99;
	errno = 0;
	ret = ioctl(fd1, DISP_IOCTL_CREATE_SESSION, &cfg);
	check(ret < 0 && errno == EINVAL, "CREATE bad mode -> EINVAL");

	memset(&cfg, 0, sizeof(cfg));
	cfg.type = DISP_SESSION_PRIMARY;
	cfg.device_id = 0;
	cfg.mode = DISP_SESSION_DIRECT_LINK_MODE;
	cfg.user = SESSION_USER_HWC;
	ret = ioctl(fd1, DISP_IOCTL_CREATE_SESSION, &cfg);
	sid = cfg.session_id;
	check(ret == 0 && sid == MAKE_DISP_SESSION(DISP_SESSION_PRIMARY, 0),
	      "CREATE primary session on fd1");

	/* Destroy from non-owner fd2 must fail with EPERM */
	errno = 0;
	ret = ioctl(fd2, DISP_IOCTL_DESTROY_SESSION, &cfg);
	check(ret < 0 && errno == EPERM, "DESTROY from non-owner -> EPERM");

	/* Shared create from fd2 (libaalservice pattern) must succeed */
	ret = ioctl(fd2, DISP_IOCTL_CREATE_SESSION, &cfg);
	check(ret == 0 && cfg.session_id == sid,
	      "CREATE shared primary session on fd2");

	/* Closing fd2 releases its ref while fd1 stays valid */
	close(fd2);
	ret = ioctl(fd1, DISP_IOCTL_DESTROY_SESSION, &cfg);
	check(ret == 0, "DESTROY primary session on fd1");

	errno = 0;
	ret = ioctl(fd1, DISP_IOCTL_DESTROY_SESSION, &cfg);
	check(ret < 0 && errno == ENOENT, "double DESTROY -> ENOENT");

	/* Create external + memory and rely on close() cleanup */
	memset(&cfg, 0, sizeof(cfg));
	cfg.type = DISP_SESSION_MEMORY;
	cfg.device_id = 1;
	ret = ioctl(fd1, DISP_IOCTL_CREATE_SESSION, &cfg);
	check(ret == 0 && cfg.session_id == MAKE_DISP_SESSION(DISP_SESSION_MEMORY, 1),
	      "CREATE memory session");
	close(fd1);

	fd1 = open(DISP_DEV, O_RDWR);
	errno = 0;
	ret = ioctl(fd1, DISP_IOCTL_DESTROY_SESSION, &cfg);
	check(ret < 0 && errno == ENOENT, "close() cleaned up un-destroyed session");
	close(fd1);
}

static void test_all_ioctls(int fd)
{
	struct disp_session_config cfg;
	struct disp_buffer_info bi;
	struct disp_session_input_config *icfg;
	struct disp_session_output_config ocfg;
	struct disp_session_info sinfo;
	struct disp_session_vsync_config vcfg;
	struct disp_session_layer_num_config lnum;
	struct disp_present_fence pf;
	struct disp_caps_info caps;
	struct disp_session_buf_info sbinfo;
	struct disp_layer_info linfo;
	struct disp_scenario_config_t sc;
	struct multi_configs mc;
	unsigned int sid, val, prev_idx;
	uint64_t prev_ts;
	int ret;

	printf("\n=== [3] All DISP_IOCTL_* (201..231) + AOD ===\n");
	memset(&cfg, 0, sizeof(cfg));
	cfg.type = DISP_SESSION_PRIMARY;
	cfg.device_id = 0;
	cfg.mode = DISP_SESSION_DIRECT_LINK_MODE;
	check(ioctl(fd, DISP_IOCTL_CREATE_SESSION, &cfg) == 0,
	      "201 CREATE_SESSION");
	sid = cfg.session_id;

	cfg.tigger_mode = TRIGGER_NORMAL;
	check(ioctl(fd, DISP_IOCTL_TRIGGER_SESSION, &cfg) == 0 &&
	      cfg.present_fence_idx >= 1, "203 TRIGGER_SESSION");
	cfg.tigger_mode = TRIGGER_MODE_MAX_NUM;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_TRIGGER_SESSION, &cfg) < 0 && errno == EINVAL,
	      "203 TRIGGER_SESSION bad mode -> EINVAL");

	memset(&bi, 0, sizeof(bi));
	bi.session_id = sid;
	ret = ioctl(fd, DISP_IOCTL_PREPARE_INPUT_BUFFER, &bi);
	check(ret == 0 && bi.index == 1 && bi.fence_fd == -1 &&
	      bi.interface_fence_fd == -1, "204 PREPARE_INPUT_BUFFER");
	prev_idx = bi.index;

	ret = ioctl(fd, DISP_IOCTL_PREPARE_OUTPUT_BUFFER, &bi);
	check(ret == 0 && bi.index == prev_idx + 1 && bi.fence_fd == -1,
	      "205 PREPARE_OUTPUT_BUFFER");

	icfg = calloc(1, sizeof(*icfg));
	check(icfg != NULL, "alloc disp_session_input_config");
	if (icfg) {
		icfg->session_id = sid;
		icfg->config_layer_num = 1;
		check(ioctl(fd, DISP_IOCTL_SET_INPUT_BUFFER, icfg) == 0,
		      "206 SET_INPUT_BUFFER valid");
		icfg->config_layer_num = A22_DISP_MAX_INPUT_CFG + 1;
		errno = 0;
		check(ioctl(fd, DISP_IOCTL_SET_INPUT_BUFFER, icfg) < 0 &&
		      errno == EINVAL, "206 SET_INPUT_BUFFER too many layers -> EINVAL");
		free(icfg);
	}

	memset(&ocfg, 0, sizeof(ocfg));
	ocfg.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_SET_OUTPUT_BUFFER, &ocfg) == 0,
	      "207 SET_OUTPUT_BUFFER");
	check(ioctl(fd, DISP_IOCTL_FRAME_CONFIG, &ocfg) == 0,
	      "221 FRAME_CONFIG");
	ocfg.session_id = 0;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_FRAME_CONFIG, &ocfg) < 0 && errno == EINVAL,
	      "221 FRAME_CONFIG sid=0 -> EINVAL");

	memset(&sinfo, 0, sizeof(sinfo));
	sinfo.session_id = sid;
	ret = ioctl(fd, DISP_IOCTL_GET_SESSION_INFO, &sinfo);
	check(ret == 0 &&
	      sinfo.displayWidth == 720 &&
	      sinfo.displayHeight == 1600 &&
	      sinfo.vsyncFPS == 60 &&
	      sinfo.updateFPS == 6000 &&
	      sinfo.displayType == DISP_IF_TYPE_DSI0 &&
	      sinfo.displayFormat == DISP_FORMAT_RGBA8888 &&
	      sinfo.isConnected == 1 &&
	      sinfo.maxLayerNum == A22_DISP_MAX_LAYERS,
	      "208 GET_SESSION_INFO primary 720x1600@60");

	memset(&sinfo, 0, sizeof(sinfo));
	sinfo.session_id = MAKE_DISP_SESSION(DISP_SESSION_EXTERNAL, 0);
	check(ioctl(fd, DISP_IOCTL_GET_SESSION_INFO, &sinfo) == 0 &&
	      sinfo.isConnected == 0, "208 GET_SESSION_INFO external disconnected");

	memset(&cfg, 0, sizeof(cfg));
	cfg.session_id = sid;
	cfg.mode = DISP_SESSION_DECOUPLE_MODE;
	check(ioctl(fd, DISP_IOCTL_SET_SESSION_MODE, &cfg) == 0,
	      "209 SET_SESSION_MODE");
	cfg.mode = DISP_INVALID_SESSION_MODE;
	check(ioctl(fd, DISP_IOCTL_GET_SESSION_MODE, &cfg) == 0 &&
	      cfg.mode == DISP_SESSION_DECOUPLE_MODE, "210 GET_SESSION_MODE");
	cfg.mode = DISP_SESSION_MODE_NUM;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_SET_SESSION_MODE, &cfg) < 0 && errno == EINVAL,
	      "209 SET_SESSION_MODE bad -> EINVAL");

	cfg.type = DISP_SESSION_PRIMARY;
	check(ioctl(fd, DISP_IOCTL_SET_SESSION_TYPE, &cfg) == 0,
	      "211 SET_SESSION_TYPE");
	cfg.type = (enum DISP_SESSION_TYPE)0;
	check(ioctl(fd, DISP_IOCTL_GET_SESSION_TYPE, &cfg) == 0 &&
	      cfg.type == DISP_SESSION_PRIMARY, "212 GET_SESSION_TYPE");

	memset(&vcfg, 0, sizeof(vcfg));
	vcfg.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_WAIT_FOR_VSYNC, &vcfg) == 0 &&
	      vcfg.vsync_cnt == 1 && vcfg.vsync_ts > 0 && vcfg.lcm_fps == 60,
	      "213 WAIT_FOR_VSYNC #1");
	prev_ts = vcfg.vsync_ts;
	check(ioctl(fd, DISP_IOCTL_WAIT_FOR_VSYNC, &vcfg) == 0 &&
	      vcfg.vsync_cnt == 2 && vcfg.vsync_ts >= prev_ts,
	      "213 WAIT_FOR_VSYNC #2 monotonic");

	lnum.session_id = sid;
	lnum.max_layer_num = 6;
	check(ioctl(fd, DISP_IOCTL_SET_MAX_LAYER_NUM, &lnum) == 0,
	      "214 SET_MAX_LAYER_NUM=6");
	memset(&sinfo, 0, sizeof(sinfo));
	sinfo.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_GET_SESSION_INFO, &sinfo) == 0 &&
	      sinfo.maxLayerNum == 6, "208 reflects maxLayerNum=6");
	lnum.max_layer_num = 0;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_SET_MAX_LAYER_NUM, &lnum) < 0 && errno == EINVAL,
	      "214 SET_MAX_LAYER_NUM=0 -> EINVAL");

	val = 0;
	check(ioctl(fd, DISP_IOCTL_GET_VSYNC_FPS, &val) == 0 && val == 60,
	      "215 GET_VSYNC_FPS == 60");
	val = 90;
	check(ioctl(fd, DISP_IOCTL_SET_VSYNC_FPS, &val) == 0,
	      "216 SET_VSYNC_FPS=90");
	val = 0;
	check(ioctl(fd, DISP_IOCTL_GET_VSYNC_FPS, &val) == 0 && val == 90,
	      "215 GET_VSYNC_FPS == 90");
	val = 999;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_SET_VSYNC_FPS, &val) < 0 && errno == EINVAL,
	      "216 SET_VSYNC_FPS=999 -> EINVAL");
	val = 60;
	check(ioctl(fd, DISP_IOCTL_SET_VSYNC_FPS, &val) == 0,
	      "216 restore VSYNC_FPS=60");

	memset(&pf, 0, sizeof(pf));
	pf.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_GET_PRESENT_FENCE, &pf) == 0 &&
	      pf.present_fence_fd == -1 && pf.present_fence_index >= 1,
	      "217 GET_PRESENT_FENCE");

	val = 123;
	check(ioctl(fd, DISP_IOCTL_GET_IS_DRIVER_SUSPEND, &val) == 0 && val == 0,
	      "218 GET_IS_DRIVER_SUSPEND == 0");

	memset(&caps, 0, sizeof(caps));
	check(ioctl(fd, DISP_IOCTL_GET_DISPLAY_CAPS, &caps) == 0 &&
	      caps.max_layer_num == A22_DISP_MAX_LAYERS &&
	      caps.rsz_list_length == 1 &&
	      caps.rsz_in_res_list[0][0] == 720 &&
	      caps.rsz_in_res_list[0][1] == 1600,
	      "219 GET_DISPLAY_CAPS");

	memset(&sbinfo, 0, sizeof(sbinfo));
	sbinfo.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_INSERT_SESSION_BUFFERS, &sbinfo) == 0,
	      "220 INSERT_SESSION_BUFFERS");

	/* Poison input_config[] pointer to prove kernel never dereferences it */
	memset(&linfo, 0, sizeof(linfo));
	linfo.input_config[0] = (struct layer_config *)(uintptr_t)0xdeadbeefUL;
	linfo.layer_num[0] = 3;
	linfo.layer_num[1] = 0;
	check(ioctl(fd, DISP_IOCTL_QUERY_VALID_LAYER, &linfo) == 0 &&
	      linfo.hrt_num == 0 && linfo.gles_head[0] == 0 &&
	      linfo.gles_tail[0] == 2 && linfo.gles_head[1] == -1,
	      "222 QUERY_VALID_LAYER safe fallback");

	sc.session_id = sid;
	sc.scenario = DISP_SCENARIO_SELF_REFRESH;
	check(ioctl(fd, DISP_IOCTL_SET_SCENARIO, &sc) == 0, "223 SET_SCENARIO");
	sc.scenario = DISP_SCENARIO_NUM;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_SET_SCENARIO, &sc) < 0 && errno == EINVAL,
	      "223 SET_SCENARIO bad -> EINVAL");

	val = sid;
	check(ioctl(fd, DISP_IOCTL_WAIT_ALL_JOBS_DONE, &val) == 0,
	      "224 WAIT_ALL_JOBS_DONE");
	val = 1;
	check(ioctl(fd, DISP_IOCTL_SCREEN_FREEZE, &val) == 0,
	      "225 SCREEN_FREEZE=1");
	val = 0;
	check(ioctl(fd, DISP_IOCTL_SCREEN_FREEZE, &val) == 0,
	      "225 SCREEN_FREEZE=0");
	val = 42;
	check(ioctl(fd, DISP_IOCTL_GET_UT_RESULT, &val) == 0 && val == 0,
	      "226 GET_UT_RESULT == 0");

	val = WAIT_FOR_REFRESH;
	check(ioctl(fd, DISP_IOCTL_WAIT_DISP_SELF_REFRESH, &val) == 0,
	      "227 WAIT_DISP_SELF_REFRESH valid");
	val = REFRESH_TYPE_NUM;
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_WAIT_DISP_SELF_REFRESH, &val) < 0 &&
	      errno == EINVAL, "227 WAIT_DISP_SELF_REFRESH bad -> EINVAL");

	val = 60;
	check(ioctl(fd, DISP_IOCTL_WAIT_FPS_CHANGE, &val) == 0,
	      "228 WAIT_FPS_CHANGE");
	val = 1;
	check(ioctl(fd, DISP_IOCTL_TOUCH_HINT, &val) == 0, "229 TOUCH_HINT");

	val = 0;
	check(ioctl(fd, DISP_IOCTL_GET_SUPPORTED_FPS, &val) == 0 && val == 60,
	      "230 GET_SUPPORTED_FPS == 60");

	memset(&mc, 0, sizeof(mc));
	check(ioctl(fd, DISP_IOCTL_GET_MULTI_CONFIGS, &mc) == 0 &&
	      mc.config_num == 1 && mc.dyn_cfgs[0].width == 720 &&
	      mc.dyn_cfgs[0].height == 1600 && mc.dyn_cfgs[0].vsyncFPS == 60,
	      "231 GET_MULTI_CONFIGS 720x1600@60");

	val = MTKFB_AOD_DOZE;
	check(ioctl(fd, MTKFB_SET_AOD_POWER_MODE, &val) == 0,
	      "AOD_POWER_MODE DOZE");
	val = MTKFB_AOD_DOZE_SUSPEND;
	check(ioctl(fd, MTKFB_SET_AOD_POWER_MODE, &val) == 0,
	      "AOD_POWER_MODE DOZE_SUSPEND");
	val = MTKFB_AOD_POWER_MODE_ERROR;
	errno = 0;
	check(ioctl(fd, MTKFB_SET_AOD_POWER_MODE, &val) < 0 && errno == EINVAL,
	      "AOD_POWER_MODE bad -> EINVAL");

	cfg.session_id = sid;
	check(ioctl(fd, DISP_IOCTL_DESTROY_SESSION, &cfg) == 0,
	      "202 DESTROY_SESSION");
}

static void test_errors_and_traps(int fd)
{
	char buf[8192];
	int n;
	static const unsigned int collisions[] = {
		COLLIDE_MMDVFS_CMD,
		COLLIDE_SMI_BWC_SET,
		COLLIDE_SMI_BWC_GET,
		COLLIDE_MTKFB_OVL,
		COLLIDE_META_RESTORE,
		COLLIDE_FACTORY_TEST,
		UNKNOWN_CMD_Q,
	};
	static const char *const collision_hex[] = {
		"0x402c4f58",
		"0xc00c4f1c",
		"0xc0384f1d",
		"0x40804f00",
		"0x40084f65",
		"0x80084f19",
		"0x00005155",
	};
	size_t i;

	printf("\n=== [4] EBADF, EFAULT, 'O' collision traps ===\n");
	errno = 0;
	check(ioctl(-1, DISP_IOCTL_GET_DISPLAY_CAPS, NULL) < 0 && errno == EBADF,
	      "ioctl(-1) -> EBADF");

	errno = 0;
	check(ioctl(fd, DISP_IOCTL_CREATE_SESSION, NULL) < 0 && errno == EFAULT,
	      "CREATE_SESSION(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_SET_INPUT_BUFFER, NULL) < 0 && errno == EFAULT,
	      "SET_INPUT_BUFFER(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_GET_SESSION_INFO, NULL) < 0 && errno == EFAULT,
	      "GET_SESSION_INFO(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_GET_DISPLAY_CAPS, NULL) < 0 && errno == EFAULT,
	      "GET_DISPLAY_CAPS(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_WAIT_FOR_VSYNC, NULL) < 0 && errno == EFAULT,
	      "WAIT_FOR_VSYNC(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, DISP_IOCTL_GET_MULTI_CONFIGS, NULL) < 0 && errno == EFAULT,
	      "GET_MULTI_CONFIGS(NULL) -> EFAULT");
	errno = 0;
	check(ioctl(fd, MTKFB_SET_AOD_POWER_MODE, NULL) < 0 && errno == EFAULT,
	      "MTKFB_SET_AOD_POWER_MODE(NULL) -> EFAULT");

	check(write_file(SHIM_SYS_DIR "/clear", "1\n") == 0,
	      "clear traps before collision test");

	for (i = 0; i < sizeof(collisions) / sizeof(collisions[0]); i++) {
		errno = 0;
		check(ioctl(fd, collisions[i], 0) < 0 && errno == ENOTTY,
		      "collision/unknown cmd -> ENOTTY");
	}

	n = read_file(SHIM_SYS_DIR "/traps", buf, sizeof(buf));
	check(n > 0, "traps table populated");
	for (i = 0; i < sizeof(collision_hex) / sizeof(collision_hex[0]); i++) {
		check(strstr(buf, collision_hex[i]) != NULL, collision_hex[i]);
	}
	check(strstr(buf, "0x40244fc9") == NULL &&
	      strstr(buf, "0x40544fd0") == NULL &&
	      strstr(buf, "0x80244fe7") == NULL,
	      "handled DISP_IOCTL_* absent from traps");
}

int main(void)
{
	int fd;

	printf("mtk_shim_disp smoke test\n");
	test_subsys_and_clear();
	test_session_lifecycle();

	fd = open(DISP_DEV, O_RDWR);
	check(fd >= 0, "reopen /dev/mtk_disp_mgr");
	if (fd >= 0) {
		test_all_ioctls(fd);
		test_errors_and_traps(fd);
		close(fd);
	}

	printf("\nSummary: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
