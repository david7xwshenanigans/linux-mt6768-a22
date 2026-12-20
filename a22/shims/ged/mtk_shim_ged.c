// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek GED bridge compatibility shim for SM-A225F (MT6768).
 *
 * Registers:
 *   - /dev/ged via mtk_shim_register_dev() (unhandled ioctls trapped by core)
 *   - /proc/ged via 7.4 proc_ops (optional via enable_proc_ged=1) matching
 *     stock-4.14 proc_create("ged", 0644, ...) so libGLES_mali.so and
 *     hwcomposer.mt6768.so can execute GED bridge ioctls without failing.
 *
 * Only exact GED_BRIDGE_IO_* commands (0xc02867xx) are handled. Unrelated
 * magic-'g' collisions (FPSGO/EARA 0x402867xx, Goodix FP, M4U 0x40046732 /
 * 0x4004673c, IncFS, FunctionFS) return -ENOIOCTLCMD on /dev/ged so
 * mtk_shim_core logs them cleanly.
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "ged_uapi_a22.h"
#include "mtk_shim_core.h"

#define GED_SHIM_MAX_BUF_SIZE	16384
#define GED_SHIM_DEFAULT_FPS	60
#define GED_SHIM_DEFAULT_PERIOD_US	16666U
#define GED_SHIM_HALF_PERIOD_US	8333U
#define GED_SHIM_LOG_HANDLE_STUB	1U

/* Gate 1 ABI asserts: outer GED_BRIDGE_PACKAGE ioctl sizes */
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_LOG_BUF_GET, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_LOG_BUF_WRITE, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_LOG_BUF_RESET, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_BOOST_GPU_FREQ, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_MONITOR_3D_FENCE, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_QUERY_INFO, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_NOTIFY_VSYNC, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_DVFS_PROBE, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_DVFS_UM_RETURN, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_EVENT_NOTIFY, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_WAIT_HW_VSYNC, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_QUERY_TARGET_FPS, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_VSYNC_WAIT, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GPU_HINT_TO_CPU, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_HINT_FORCE_MDP, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_QUERY_DVFS_FREQ_PRED, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_QUERY_GPU_DVFS_INFO, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GE_ALLOC, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GE_GET, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GE_SET, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GPU_TIMESTAMP, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GE_INFO, struct ged_bridge_package);
MTK_SHIM_ASSERT_IOCTL_SIZE(GED_BRIDGE_IO_GPU_TUNER_STATUS, struct ged_bridge_package);

/* Gate 1 ABI asserts: stock-4.14 arm64 struct layouts */
_Static_assert(sizeof(struct ged_bridge_package) == 40, "ged_bridge_package != 40");
_Static_assert(offsetof(struct ged_bridge_package, pvParamIn) == 8, "pvParamIn offset");
_Static_assert(offsetof(struct ged_bridge_package, i32InBufferSize) == 16, "in size offset");
_Static_assert(offsetof(struct ged_bridge_package, pvParamOut) == 24, "pvParamOut offset");
_Static_assert(offsetof(struct ged_bridge_package, i32OutBufferSize) == 32, "out size offset");
_Static_assert(sizeof(struct ged_dvfs_um_query_pack) == 72, "dvfs_um_query_pack != 72");
_Static_assert(sizeof(struct ged_bridge_in_logbufget) == 64, "in_logbufget != 64");
_Static_assert(sizeof(struct ged_bridge_out_logbufget) == 8, "out_logbufget != 8");
_Static_assert(sizeof(struct ged_bridge_in_logbufwrite) == 328, "in_logbufwrite != 328");
_Static_assert(sizeof(struct ged_bridge_out_logbufwrite) == 4, "out_logbufwrite != 4");
_Static_assert(sizeof(struct ged_bridge_in_logbufreset) == 4, "in_logbufreset != 4");
_Static_assert(sizeof(struct ged_bridge_out_logbufreset) == 4, "out_logbufreset != 4");
_Static_assert(sizeof(struct ged_bridge_in_boostgpufreq) == 4, "in_boostgpufreq != 4");
_Static_assert(sizeof(struct ged_bridge_out_boostgpufreq) == 4, "out_boostgpufreq != 4");
_Static_assert(sizeof(struct ged_bridge_in_monitor3dfence) == 4, "in_monitor3dfence != 4");
_Static_assert(sizeof(struct ged_bridge_out_monitor3dfence) == 4, "out_monitor3dfence != 4");
_Static_assert(sizeof(struct ged_bridge_in_query_info) == 4, "in_query_info != 4");
_Static_assert(sizeof(struct ged_bridge_out_query_info) == 8, "out_query_info != 8");
_Static_assert(sizeof(struct ged_bridge_in_notify_vsync) == 4, "in_notify_vsync != 4");
_Static_assert(sizeof(struct ged_bridge_out_notify_vsync) == 80, "out_notify_vsync != 80");
_Static_assert(sizeof(struct ged_bridge_in_dvfs_probe) == 4, "in_dvfs_probe != 4");
_Static_assert(sizeof(struct ged_bridge_out_dvfs_probe) == 4, "out_dvfs_probe != 4");
_Static_assert(sizeof(struct ged_bridge_in_dvfs_um_return) == 16, "in_dvfs_um_return != 16");
_Static_assert(sizeof(struct ged_bridge_out_dvfs_um_return) == 4, "out_dvfs_um_return != 4");
_Static_assert(sizeof(struct ged_bridge_in_event_notify) == 8, "in_event_notify != 8");
_Static_assert(sizeof(struct ged_bridge_out_event_notify) == 4, "out_event_notify != 4");
_Static_assert(sizeof(struct ged_bridge_in_wait_hw_vsync) == 4, "in_wait_hw_vsync != 4");
_Static_assert(sizeof(struct ged_bridge_out_wait_hw_vsync) == 4, "out_wait_hw_vsync != 4");
_Static_assert(sizeof(struct ged_bridge_in_query_target_fps) == 24, "in_query_target_fps != 24");
_Static_assert(sizeof(struct ged_bridge_out_query_target_fps) == 4, "out_query_target_fps != 4");
_Static_assert(sizeof(struct ged_bridge_in_gpu_hint_to_cpu) == 12, "in_gpu_hint_to_cpu != 12");
_Static_assert(sizeof(struct ged_bridge_out_gpu_hint_to_cpu) == 12, "out_gpu_hint_to_cpu != 12");
_Static_assert(sizeof(struct ged_bridge_in_hint_force_mdp) == 8, "in_hint_force_mdp != 8");
_Static_assert(sizeof(struct ged_bridge_out_hint_force_mdp) == 8, "out_hint_force_mdp != 8");
_Static_assert(sizeof(struct ged_bridge_in_query_dvfs_freq_pred) == 8, "in_query_dvfs_freq_pred != 8");
_Static_assert(sizeof(struct ged_bridge_out_query_dvfs_freq_pred) == 16, "out_query_dvfs_freq_pred != 16");
_Static_assert(sizeof(struct ged_bridge_in_query_gpu_dvfs_info) == 12, "in_query_gpu_dvfs_info != 12");
_Static_assert(sizeof(struct ged_bridge_out_query_gpu_dvfs_info) == 32, "out_query_gpu_dvfs_info != 32");
_Static_assert(sizeof(struct ged_bridge_in_gpu_timestamp) == 32, "in_gpu_timestamp != 32");
_Static_assert(sizeof(struct ged_bridge_out_gpu_timestamp) == 8, "out_gpu_timestamp != 8");
_Static_assert(sizeof(struct ged_bridge_in_ge_alloc) == 4, "in_ge_alloc != 4");
_Static_assert(sizeof(struct ged_bridge_out_ge_alloc) == 8, "out_ge_alloc != 8");
_Static_assert(sizeof(struct ged_bridge_in_ge_get) == 16, "in_ge_get != 16");
_Static_assert(sizeof(struct ged_bridge_out_ge_get) == 4, "out_ge_get != 4");
_Static_assert(sizeof(struct ged_bridge_in_ge_set) == 16, "in_ge_set != 16");
_Static_assert(sizeof(struct ged_bridge_out_ge_set) == 4, "out_ge_set != 4");
_Static_assert(sizeof(struct ged_bridge_in_ge_info) == 4, "in_ge_info != 4");
_Static_assert(sizeof(struct ged_bridge_out_ge_info) == 16, "out_ge_info != 16");
_Static_assert(sizeof(struct ged_bridge_in_gpu_tuner_status) == 128, "in_gpu_tuner_status != 128");
_Static_assert(sizeof(struct ged_bridge_out_gpu_tuner_status) == 4, "out_gpu_tuner_status != 4");

static bool enable_proc_ged = true;
module_param(enable_proc_ged, bool, 0444);
MODULE_PARM_DESC(enable_proc_ged, "Register /proc/ged stub (default: true)");

static unsigned int ged_boost_enable = 1;
module_param(ged_boost_enable, uint, 0644);
MODULE_PARM_DESC(ged_boost_enable, "GED boost enable compatibility flag");

static int ged_force_mdp_enable;
module_param(ged_force_mdp_enable, int, 0644);
MODULE_PARM_DESC(ged_force_mdp_enable, "GED force MDP hint flag");

static const char ged_status_text[] = "ged_shim=1\n";
static struct proc_dir_entry *ged_proc_entry;

static bool ged_is_bridge_cmd(unsigned int cmd)
{
	switch (cmd) {
	case GED_BRIDGE_IO_LOG_BUF_GET:
	case GED_BRIDGE_IO_LOG_BUF_WRITE:
	case GED_BRIDGE_IO_LOG_BUF_RESET:
	case GED_BRIDGE_IO_BOOST_GPU_FREQ:
	case GED_BRIDGE_IO_MONITOR_3D_FENCE:
	case GED_BRIDGE_IO_QUERY_INFO:
	case GED_BRIDGE_IO_NOTIFY_VSYNC:
	case GED_BRIDGE_IO_DVFS_PROBE:
	case GED_BRIDGE_IO_DVFS_UM_RETURN:
	case GED_BRIDGE_IO_EVENT_NOTIFY:
	case GED_BRIDGE_IO_WAIT_HW_VSYNC:
	case GED_BRIDGE_IO_QUERY_TARGET_FPS:
	case GED_BRIDGE_IO_VSYNC_WAIT:
	case GED_BRIDGE_IO_GPU_HINT_TO_CPU:
	case GED_BRIDGE_IO_HINT_FORCE_MDP:
	case GED_BRIDGE_IO_QUERY_DVFS_FREQ_PRED:
	case GED_BRIDGE_IO_QUERY_GPU_DVFS_INFO:
	case GED_BRIDGE_IO_GE_ALLOC:
	case GED_BRIDGE_IO_GE_GET:
	case GED_BRIDGE_IO_GE_SET:
	case GED_BRIDGE_IO_GPU_TIMESTAMP:
	case GED_BRIDGE_IO_GE_INFO:
	case GED_BRIDGE_IO_GPU_TUNER_STATUS:
		return true;
	default:
		return false;
	}
}

static int ged_bridge_min_sizes(unsigned int bridge_id,
				size_t *min_in, size_t *min_out)
{
	switch (bridge_id) {
	case GED_BRIDGE_COMMAND_LOG_BUF_GET:
		*min_in = sizeof(struct ged_bridge_in_logbufget);
		*min_out = sizeof(struct ged_bridge_out_logbufget);
		return 0;
	case GED_BRIDGE_COMMAND_LOG_BUF_WRITE:
		*min_in = sizeof(struct ged_bridge_in_logbufwrite);
		*min_out = sizeof(struct ged_bridge_out_logbufwrite);
		return 0;
	case GED_BRIDGE_COMMAND_LOG_BUF_RESET:
		*min_in = sizeof(struct ged_bridge_in_logbufreset);
		*min_out = sizeof(struct ged_bridge_out_logbufreset);
		return 0;
	case GED_BRIDGE_COMMAND_BOOST_GPU_FREQ:
		*min_in = sizeof(struct ged_bridge_in_boostgpufreq);
		*min_out = sizeof(struct ged_bridge_out_boostgpufreq);
		return 0;
	case GED_BRIDGE_COMMAND_MONITOR_3D_FENCE:
		*min_in = sizeof(struct ged_bridge_in_monitor3dfence);
		*min_out = sizeof(struct ged_bridge_out_monitor3dfence);
		return 0;
	case GED_BRIDGE_COMMAND_QUERY_INFO:
		*min_in = sizeof(struct ged_bridge_in_query_info);
		*min_out = sizeof(struct ged_bridge_out_query_info);
		return 0;
	case GED_BRIDGE_COMMAND_NOTIFY_VSYNC:
		*min_in = sizeof(struct ged_bridge_in_notify_vsync);
		*min_out = sizeof(struct ged_bridge_out_notify_vsync);
		return 0;
	case GED_BRIDGE_COMMAND_DVFS_PROBE:
		*min_in = sizeof(struct ged_bridge_in_dvfs_probe);
		*min_out = sizeof(struct ged_bridge_out_dvfs_probe);
		return 0;
	case GED_BRIDGE_COMMAND_DVFS_UM_RETURN:
		*min_in = sizeof(struct ged_bridge_in_dvfs_um_return);
		*min_out = sizeof(struct ged_bridge_out_dvfs_um_return);
		return 0;
	case GED_BRIDGE_COMMAND_EVENT_NOTIFY:
		*min_in = sizeof(struct ged_bridge_in_event_notify);
		*min_out = sizeof(struct ged_bridge_out_event_notify);
		return 0;
	case GED_BRIDGE_COMMAND_WAIT_HW_VSYNC:
		*min_in = sizeof(struct ged_bridge_in_wait_hw_vsync);
		*min_out = sizeof(struct ged_bridge_out_wait_hw_vsync);
		return 0;
	case GED_BRIDGE_COMMAND_QUERY_TARGET_FPS:
		*min_in = sizeof(struct ged_bridge_in_query_target_fps);
		*min_out = sizeof(struct ged_bridge_out_query_target_fps);
		return 0;
	case GED_BRIDGE_COMMAND_GPU_HINT_TO_CPU:
		*min_in = sizeof(struct ged_bridge_in_gpu_hint_to_cpu);
		*min_out = sizeof(struct ged_bridge_out_gpu_hint_to_cpu);
		return 0;
	case GED_BRIDGE_COMMAND_HINT_FORCE_MDP:
		*min_in = sizeof(struct ged_bridge_in_hint_force_mdp);
		*min_out = sizeof(struct ged_bridge_out_hint_force_mdp);
		return 0;
	case GED_BRIDGE_COMMAND_QUERY_DVFS_FREQ_PRED:
		*min_in = sizeof(struct ged_bridge_in_query_dvfs_freq_pred);
		*min_out = sizeof(struct ged_bridge_out_query_dvfs_freq_pred);
		return 0;
	case GED_BRIDGE_COMMAND_QUERY_GPU_DVFS_INFO:
		*min_in = sizeof(struct ged_bridge_in_query_gpu_dvfs_info);
		*min_out = sizeof(struct ged_bridge_out_query_gpu_dvfs_info);
		return 0;
	case GED_BRIDGE_COMMAND_GE_ALLOC:
		*min_in = sizeof(struct ged_bridge_in_ge_alloc);
		*min_out = sizeof(struct ged_bridge_out_ge_alloc);
		return 0;
	case GED_BRIDGE_COMMAND_GE_GET:
		*min_in = sizeof(struct ged_bridge_in_ge_get);
		*min_out = sizeof(struct ged_bridge_out_ge_get);
		return 0;
	case GED_BRIDGE_COMMAND_GE_SET:
		*min_in = sizeof(struct ged_bridge_in_ge_set);
		*min_out = sizeof(struct ged_bridge_out_ge_set);
		return 0;
	case GED_BRIDGE_COMMAND_GPU_TIMESTAMP:
		*min_in = sizeof(struct ged_bridge_in_gpu_timestamp);
		*min_out = sizeof(struct ged_bridge_out_gpu_timestamp);
		return 0;
	case GED_BRIDGE_COMMAND_GE_INFO:
		*min_in = sizeof(struct ged_bridge_in_ge_info);
		*min_out = sizeof(struct ged_bridge_out_ge_info);
		return 0;
	case GED_BRIDGE_COMMAND_GPU_TUNER_STATUS:
		*min_in = sizeof(struct ged_bridge_in_gpu_tuner_status);
		*min_out = sizeof(struct ged_bridge_out_gpu_tuner_status);
		return 0;
	default:
		return -ENOIOCTLCMD;
	}
}

static __u64 ged_query_info_default(int e_type)
{
	switch (e_type) {
	case GED_IDLE:
		return 100;
	case GED_PRE_HALF_PERIOD:
		return GED_SHIM_HALF_PERIOD_US;
	case GED_FPS:
		return GED_SHIM_DEFAULT_FPS;
	default:
		return 0;
	}
}

static void ged_exec_bridge(unsigned int bridge_id,
			    void *pv_in, size_t in_len,
			    void *pv_out, size_t out_len)
{
	switch (bridge_id) {
	case GED_BRIDGE_COMMAND_LOG_BUF_GET: {
		struct ged_bridge_out_logbufget *out = pv_out;

		out->eError = GED_OK;
		out->hLogBuf = GED_SHIM_LOG_HANDLE_STUB;
		break;
	}
	case GED_BRIDGE_COMMAND_LOG_BUF_WRITE: {
		struct ged_bridge_in_logbufwrite *in = pv_in;
		struct ged_bridge_out_logbufwrite *out = pv_out;

		in->acLogBuf[GED_BRIDGE_IN_LOGBUF_SIZE - 1] = '\0';
		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_LOG_BUF_RESET: {
		struct ged_bridge_out_logbufreset *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_BOOST_GPU_FREQ: {
		struct ged_bridge_out_boostgpufreq *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_MONITOR_3D_FENCE: {
		struct ged_bridge_out_monitor3dfence *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_QUERY_INFO: {
		struct ged_bridge_in_query_info *in = pv_in;
		struct ged_bridge_out_query_info *out = pv_out;

		out->retrieve = ged_query_info_default(in->eType);
		break;
	}
	case GED_BRIDGE_COMMAND_NOTIFY_VSYNC: {
		struct ged_bridge_out_notify_vsync *out = pv_out;

		out->sQueryData.ui32TargetPeriod_us = GED_SHIM_DEFAULT_PERIOD_US;
		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_DVFS_PROBE: {
		struct ged_bridge_out_dvfs_probe *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_DVFS_UM_RETURN: {
		struct ged_bridge_out_dvfs_um_return *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_EVENT_NOTIFY: {
		struct ged_bridge_out_event_notify *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_WAIT_HW_VSYNC: {
		struct ged_bridge_out_wait_hw_vsync *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_QUERY_TARGET_FPS: {
		struct ged_bridge_out_query_target_fps *out = pv_out;

		out->fps = GED_SHIM_DEFAULT_FPS;
		break;
	}
	case GED_BRIDGE_COMMAND_GPU_HINT_TO_CPU: {
		struct ged_bridge_out_gpu_hint_to_cpu *out = pv_out;

		out->eError = GED_OK;
		out->boost_flag = 0;
		out->boost_value = 0;
		break;
	}
	case GED_BRIDGE_COMMAND_HINT_FORCE_MDP: {
		struct ged_bridge_in_hint_force_mdp *in = pv_in;
		struct ged_bridge_out_hint_force_mdp *out = pv_out;

		if (in->hint != -1)
			WRITE_ONCE(ged_force_mdp_enable, in->hint);
		else
			out->mdp_flag = READ_ONCE(ged_force_mdp_enable);
		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_QUERY_DVFS_FREQ_PRED: {
		struct ged_bridge_out_query_dvfs_freq_pred *out = pv_out;

		out->eError = GED_OK;
		break;
	}
	case GED_BRIDGE_COMMAND_QUERY_GPU_DVFS_INFO: {
		struct ged_bridge_out_query_gpu_dvfs_info *out = pv_out;

		out->eError = GED_OK;
		out->target_fps = GED_SHIM_DEFAULT_FPS;
		break;
	}
	case GED_BRIDGE_COMMAND_GE_ALLOC: {
		struct ged_bridge_in_ge_alloc *in = pv_in;
		struct ged_bridge_out_ge_alloc *out = pv_out;
		size_t max_regions = (in_len - sizeof(*in)) / sizeof(__u32);

		out->ge_fd = -1;
		if (in->region_num < 0 ||
		    in->region_num > GED_GE_ALLOC_STRUCT_NUM ||
		    (size_t)in->region_num > max_regions)
			out->eError = GED_ERROR_INVALID_PARAMS;
		else
			out->eError = GED_ERROR_FAIL;
		break;
	}
	case GED_BRIDGE_COMMAND_GE_GET: {
		struct ged_bridge_in_ge_get *in = pv_in;
		struct ged_bridge_out_ge_get *out = pv_out;
		size_t max_words = (out_len - sizeof(*out)) / sizeof(__u32);

		if (in->uint32_offset < 0 || in->uint32_size < 0 ||
		    (size_t)in->uint32_size > max_words)
			out->eError = GED_ERROR_INVALID_PARAMS;
		else
			out->eError = GED_ERROR_FAIL;
		break;
	}
	case GED_BRIDGE_COMMAND_GE_SET: {
		struct ged_bridge_in_ge_set *in = pv_in;
		struct ged_bridge_out_ge_set *out = pv_out;
		size_t max_words = (in_len - sizeof(*in)) / sizeof(__u32);

		if (in->uint32_offset < 0 || in->uint32_size < 0 ||
		    (size_t)in->uint32_size > max_words)
			out->eError = GED_ERROR_INVALID_PARAMS;
		else
			out->eError = GED_ERROR_FAIL;
		break;
	}
	case GED_BRIDGE_COMMAND_GPU_TIMESTAMP: {
		struct ged_bridge_out_gpu_timestamp *out = pv_out;

		out->eError = GED_OK;
		out->is_ged_kpi_enabled = 0;
		break;
	}
	case GED_BRIDGE_COMMAND_GE_INFO: {
		struct ged_bridge_out_ge_info *out = pv_out;

		out->unique_id = 0;
		out->eError = GED_ERROR_FAIL;
		break;
	}
	case GED_BRIDGE_COMMAND_GPU_TUNER_STATUS: {
		struct ged_bridge_in_gpu_tuner_status *in = pv_in;
		struct ged_bridge_out_gpu_tuner_status *out = pv_out;

		in->name[GPU_TUNER_BUF_NAME_LEN - 1] = '\0';
		out->feature = 0;
		break;
	}
	default:
		break;
	}
}

static long ged_dispatch_pkg(const struct ged_bridge_package *pkg)
{
	unsigned int bridge_id = GED_GET_BRIDGE_ID(pkg->ui32FunctionID);
	size_t min_in, min_out, in_len, out_len;
	void *pv_in = NULL;
	void *pv_out = NULL;
	long ret;

	if (pkg->i32Size != 0 &&
	    pkg->i32Size != (int32_t)sizeof(struct ged_bridge_package))
		return -EINVAL;

	/* VSYNC_WAIT has no IN/OUT payload structs in stock-4.14. */
	if (bridge_id == GED_BRIDGE_COMMAND_VSYNC_WAIT)
		return 0;

	ret = ged_bridge_min_sizes(bridge_id, &min_in, &min_out);
	if (ret)
		return ret;

	if (pkg->i32InBufferSize <= 0 || pkg->i32OutBufferSize <= 0)
		return -EINVAL;
	if (pkg->i32InBufferSize > GED_SHIM_MAX_BUF_SIZE ||
	    pkg->i32OutBufferSize > GED_SHIM_MAX_BUF_SIZE)
		return -EINVAL;

	in_len = (size_t)pkg->i32InBufferSize;
	out_len = (size_t)pkg->i32OutBufferSize;
	if (in_len < min_in || out_len < min_out)
		return -EINVAL;

	if (!pkg->pvParamIn || !pkg->pvParamOut)
		return -EFAULT;

	pv_in = kmalloc(in_len, GFP_KERNEL);
	if (!pv_in)
		return -ENOMEM;

	pv_out = kzalloc(out_len, GFP_KERNEL);
	if (!pv_out) {
		ret = -ENOMEM;
		goto out_free;
	}

	if (copy_from_user(pv_in, u64_to_user_ptr(pkg->pvParamIn), in_len)) {
		ret = -EFAULT;
		goto out_free;
	}

	ged_exec_bridge(bridge_id, pv_in, in_len, pv_out, out_len);

	if (copy_to_user(u64_to_user_ptr(pkg->pvParamOut), pv_out, out_len)) {
		ret = -EFAULT;
		goto out_free;
	}

	ret = 0;

out_free:
	kfree(pv_out);
	kfree(pv_in);
	return ret;
}

static int ged_dev_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;
	return 0;
}

static int ged_dev_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	module_put(THIS_MODULE);
	return 0;
}

static ssize_t ged_dev_read(struct mtk_shim_dev *sdev, struct file *filp,
			    char __user *buf, size_t count, loff_t *ppos)
{
	return simple_read_from_buffer(buf, count, ppos,
				       ged_status_text,
				       sizeof(ged_status_text) - 1);
}

static ssize_t ged_dev_write(struct mtk_shim_dev *sdev, struct file *filp,
			     const char __user *buf, size_t count, loff_t *ppos)
{
	return -EINVAL;
}

static long ged_dev_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			  unsigned int cmd, unsigned long arg)
{
	struct ged_bridge_package pkg;

	if (!ged_is_bridge_cmd(cmd))
		return -ENOIOCTLCMD;

	if (copy_from_user(&pkg, (void __user *)arg, sizeof(pkg)))
		return -EFAULT;

	return ged_dispatch_pkg(&pkg);
}

static ssize_t ged_proc_read_buf(struct file *file, char *buf,
				 size_t count, loff_t *ppos)
{
	size_t len = sizeof(ged_status_text) - 1;
	size_t avail;

	if (*ppos >= len)
		return 0;
	avail = min(count, len - (size_t)*ppos);
	memcpy(buf, ged_status_text + *ppos, avail);
	*ppos += avail;
	return (ssize_t)avail;
}

static long ged_proc_ioctl_buf(struct file *file, unsigned int cmd, void *buf)
{
	const struct ged_bridge_package *pkg = buf;
	long ret;

	if (!ged_is_bridge_cmd(cmd))
		return -ENOTTY;

	ret = ged_dispatch_pkg(pkg);
	return (ret == -ENOIOCTLCMD) ? -ENOTTY : ret;
}

static const struct proc_ioctl_arg ged_proc_ioctl_args[] = {
	PROC_IOCTL_IOC(GED_BRIDGE_IO_LOG_BUF_GET),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_LOG_BUF_WRITE),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_LOG_BUF_RESET),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_BOOST_GPU_FREQ),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_MONITOR_3D_FENCE),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_QUERY_INFO),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_NOTIFY_VSYNC),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_DVFS_PROBE),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_DVFS_UM_RETURN),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_EVENT_NOTIFY),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_WAIT_HW_VSYNC),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_QUERY_TARGET_FPS),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_VSYNC_WAIT),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GPU_HINT_TO_CPU),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_HINT_FORCE_MDP),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_QUERY_DVFS_FREQ_PRED),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_QUERY_GPU_DVFS_INFO),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GE_ALLOC),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GE_GET),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GE_SET),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GPU_TIMESTAMP),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GE_INFO),
	PROC_IOCTL_IOC(GED_BRIDGE_IO_GPU_TUNER_STATUS),
};

static const struct proc_ops ged_proc_ops = {
	.proc_read_buf		= ged_proc_read_buf,
	.proc_ioctl_buf		= ged_proc_ioctl_buf,
	.proc_ioctl_args	= ged_proc_ioctl_args,
	.proc_nr_ioctl_args	= ARRAY_SIZE(ged_proc_ioctl_args),
};

static struct mtk_shim_subsys ged_subsys = {
	.name = "ged",
	.version = "1.0",
};

static struct mtk_shim_dev ged_dev = {
	.subsys = "ged",
	.dev_name = "ged",
	.mode = 0660,
	.open = ged_dev_open,
	.release = ged_dev_release,
	.read = ged_dev_read,
	.write = ged_dev_write,
	.ioctl = ged_dev_ioctl,
};

static int __init mtk_shim_ged_init(void)
{
	int ret;

	ret = mtk_shim_register_subsys(&ged_subsys);
	if (ret)
		return ret;

	ret = mtk_shim_register_dev(&ged_dev);
	if (ret)
		goto err_unreg_subsys;

	if (enable_proc_ged) {
		ged_proc_entry = proc_create("ged", 0644, NULL, &ged_proc_ops);
		if (!ged_proc_entry) {
			shim_err("ged: failed to create /proc/ged\n");
			ret = -ENOMEM;
			goto err_unreg_dev;
		}
	}

	shim_info("ged shim loaded (/dev/ged%s)\n",
		  ged_proc_entry ? ", /proc/ged" : "");
	return 0;

err_unreg_dev:
	mtk_shim_unregister_dev(&ged_dev);
err_unreg_subsys:
	mtk_shim_unregister_subsys(&ged_subsys);
	return ret;
}

static void __exit mtk_shim_ged_exit(void)
{
	if (ged_proc_entry) {
		proc_remove(ged_proc_entry);
		ged_proc_entry = NULL;
	}
	mtk_shim_unregister_dev(&ged_dev);
	mtk_shim_unregister_subsys(&ged_subsys);
	shim_info("ged shim unloaded\n");
}

module_init(mtk_shim_ged_init);
module_exit(mtk_shim_ged_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("SM-A225F mainline compat");
MODULE_DESCRIPTION("MTK GED bridge compatibility shim (/dev/ged, /proc/ged)");
