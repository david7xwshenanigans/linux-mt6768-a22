/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Stock SM-A225F (4.14.186) GED bridge UAPI definitions for arm64.
 *
 * Derived from:
 *   drivers/misc/mediatek/gpu/ged/include/ged_bridge_id.h
 *   drivers/misc/mediatek/gpu/ged/include/ged_type.h
 *   drivers/misc/mediatek/gpu/ged/src/ged_ge.h
 *
 * All GED bridge ioctls use magic 'g' (0x67) with _IOWR (dir=3) and
 * struct ged_bridge_package (40 bytes on arm64: 0xc02867xx). This cleanly
 * distinguishes them from FPSGO/EARA (0x402867xx, dir=W), Goodix FP
 * (0x80016700 / 0x400467xx / 0x000067xx), M4U (0x40046732 / 0x4004673c),
 * IncFS, and FunctionFS commands that share magic 'g' in slices/0x67.md.
 */

#ifndef GED_UAPI_A22_H
#define GED_UAPI_A22_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define GED_MAGIC			'g'
#define GED_BRIDGE_IN_LOGBUF_SIZE	320
#define GED_LOG_BUF_NAME_LENGTH		64
#define GPU_TUNER_BUF_NAME_LEN		128
#define GED_GE_ALLOC_STRUCT_NUM		18

/* GED_ERROR values */
#define GED_OK				0
#define GED_ERROR_FAIL			1
#define GED_ERROR_OOM			2
#define GED_ERROR_OUT_OF_FD		3
#define GED_ERROR_FAIL_WITH_LIMIT	4
#define GED_ERROR_TIMEOUT		5
#define GED_ERROR_CMD_NOT_PROCESSED	6
#define GED_ERROR_INVALID_PARAMS	7
#define GED_ERROR_INTENTIONAL_BLOCK	8

/* GED_INFO query types */
#define GED_LOADING			0
#define GED_IDLE			1
#define GED_BLOCKING			2
#define GED_PRE_FREQ			3
#define GED_PRE_FREQ_IDX		4
#define GED_CUR_FREQ			5
#define GED_CUR_FREQ_IDX		6
#define GED_MAX_FREQ_IDX		7
#define GED_MAX_FREQ_IDX_FREQ		8
#define GED_MIN_FREQ_IDX		9
#define GED_MIN_FREQ_IDX_FREQ		10
#define GED_3D_FENCE_DONE_TIME		11
#define GED_VSYNC_OFFSET		12
#define GED_EVENT_STATUS		13
#define GED_EVENT_DEBUG_STATUS		14
#define GED_EVENT_GAS_MODE		15
#define GED_SRV_SUICIDE			16
#define GED_PRE_HALF_PERIOD		17
#define GED_LATEST_START		18
#define GED_FPS				19
#define GED_INFO_SIZE			20

/* GED_VSYNC_TYPE values */
#define GED_VSYNC_SW_EVENT		0
#define GED_VSYNC_HW_EVENT		1

/*
 * Matches stock-4.14 struct GED_BRIDGE_PACKAGE on arm64 (40 bytes).
 * User pointers are typed as __u64 so kernel and userspace share the exact
 * same layout without pointer-width or sparse warnings.
 */
struct ged_bridge_package {
	__u32 ui32FunctionID;
	__s32 i32Size;
	__u64 pvParamIn;
	__s32 i32InBufferSize;
	__u64 pvParamOut;
	__s32 i32OutBufferSize;
};

#define GED_IOWR(index)		_IOWR(GED_MAGIC, (index), struct ged_bridge_package)
#define GED_GET_BRIDGE_ID(x)	_IOC_NR(x)

/* Stock-4.14 GED bridge command IDs */
#define GED_BRIDGE_COMMAND_LOG_BUF_GET		0
#define GED_BRIDGE_COMMAND_LOG_BUF_WRITE	1
#define GED_BRIDGE_COMMAND_LOG_BUF_RESET	2
#define GED_BRIDGE_COMMAND_BOOST_GPU_FREQ	3
#define GED_BRIDGE_COMMAND_MONITOR_3D_FENCE	4
#define GED_BRIDGE_COMMAND_QUERY_INFO		5
#define GED_BRIDGE_COMMAND_NOTIFY_VSYNC		6
#define GED_BRIDGE_COMMAND_DVFS_PROBE		7
#define GED_BRIDGE_COMMAND_DVFS_UM_RETURN	8
#define GED_BRIDGE_COMMAND_EVENT_NOTIFY		9
#define GED_BRIDGE_COMMAND_WAIT_HW_VSYNC	10
#define GED_BRIDGE_COMMAND_QUERY_TARGET_FPS	11
#define GED_BRIDGE_COMMAND_VSYNC_WAIT		12
#define GED_BRIDGE_COMMAND_GPU_HINT_TO_CPU	13
#define GED_BRIDGE_COMMAND_HINT_FORCE_MDP	14
#define GED_BRIDGE_COMMAND_QUERY_DVFS_FREQ_PRED	15
#define GED_BRIDGE_COMMAND_QUERY_GPU_DVFS_INFO	16

#define GED_BRIDGE_COMMAND_GE_ALLOC		100
#define GED_BRIDGE_COMMAND_GE_GET		101
#define GED_BRIDGE_COMMAND_GE_SET		102
#define GED_BRIDGE_COMMAND_GPU_TIMESTAMP	103
#define GED_BRIDGE_COMMAND_TARGET_FPS		104
#define GED_BRIDGE_COMMAND_GE_INFO		105
#define GED_BRIDGE_COMMAND_GPU_TUNER_STATUS	106

/* Stock-4.14 GED bridge ioctl numbers (0xc02867xx on arm64) */
#define GED_BRIDGE_IO_LOG_BUF_GET		GED_IOWR(GED_BRIDGE_COMMAND_LOG_BUF_GET)
#define GED_BRIDGE_IO_LOG_BUF_WRITE		GED_IOWR(GED_BRIDGE_COMMAND_LOG_BUF_WRITE)
#define GED_BRIDGE_IO_LOG_BUF_RESET		GED_IOWR(GED_BRIDGE_COMMAND_LOG_BUF_RESET)
#define GED_BRIDGE_IO_BOOST_GPU_FREQ		GED_IOWR(GED_BRIDGE_COMMAND_BOOST_GPU_FREQ)
#define GED_BRIDGE_IO_MONITOR_3D_FENCE		GED_IOWR(GED_BRIDGE_COMMAND_MONITOR_3D_FENCE)
#define GED_BRIDGE_IO_QUERY_INFO		GED_IOWR(GED_BRIDGE_COMMAND_QUERY_INFO)
#define GED_BRIDGE_IO_NOTIFY_VSYNC		GED_IOWR(GED_BRIDGE_COMMAND_NOTIFY_VSYNC)
#define GED_BRIDGE_IO_DVFS_PROBE		GED_IOWR(GED_BRIDGE_COMMAND_DVFS_PROBE)
#define GED_BRIDGE_IO_DVFS_UM_RETURN		GED_IOWR(GED_BRIDGE_COMMAND_DVFS_UM_RETURN)
#define GED_BRIDGE_IO_EVENT_NOTIFY		GED_IOWR(GED_BRIDGE_COMMAND_EVENT_NOTIFY)
#define GED_BRIDGE_IO_WAIT_HW_VSYNC		GED_IOWR(GED_BRIDGE_COMMAND_WAIT_HW_VSYNC)
#define GED_BRIDGE_IO_QUERY_TARGET_FPS		GED_IOWR(GED_BRIDGE_COMMAND_QUERY_TARGET_FPS)
#define GED_BRIDGE_IO_VSYNC_WAIT		GED_IOWR(GED_BRIDGE_COMMAND_VSYNC_WAIT)
#define GED_BRIDGE_IO_GPU_HINT_TO_CPU		GED_IOWR(GED_BRIDGE_COMMAND_GPU_HINT_TO_CPU)
#define GED_BRIDGE_IO_HINT_FORCE_MDP		GED_IOWR(GED_BRIDGE_COMMAND_HINT_FORCE_MDP)
#define GED_BRIDGE_IO_QUERY_DVFS_FREQ_PRED	GED_IOWR(GED_BRIDGE_COMMAND_QUERY_DVFS_FREQ_PRED)
#define GED_BRIDGE_IO_QUERY_GPU_DVFS_INFO	GED_IOWR(GED_BRIDGE_COMMAND_QUERY_GPU_DVFS_INFO)
#define GED_BRIDGE_IO_GE_ALLOC			GED_IOWR(GED_BRIDGE_COMMAND_GE_ALLOC)
#define GED_BRIDGE_IO_GE_GET			GED_IOWR(GED_BRIDGE_COMMAND_GE_GET)
#define GED_BRIDGE_IO_GE_SET			GED_IOWR(GED_BRIDGE_COMMAND_GE_SET)
#define GED_BRIDGE_IO_GPU_TIMESTAMP		GED_IOWR(GED_BRIDGE_COMMAND_GPU_TIMESTAMP)
#define GED_BRIDGE_IO_GE_INFO			GED_IOWR(GED_BRIDGE_COMMAND_GE_INFO)
#define GED_BRIDGE_IO_GPU_TUNER_STATUS		GED_IOWR(GED_BRIDGE_COMMAND_GPU_TUNER_STATUS)

/* Matches stock-4.14 struct GED_DVFS_UM_QUERY_PACK (72 bytes) */
struct ged_dvfs_um_query_pack {
	char bFirstBorn;
	unsigned int ui32GPULoading;
	unsigned int ui32GPUFreqID;
	unsigned int gpu_cur_freq;
	unsigned int gpu_pre_freq;
	long long usT;
	long long nsOffset;
	unsigned long long ul3DFenceDoneTime;
	unsigned long long ulPreCalResetTS_us;
	unsigned long long ulWorkingPeriod_us;
	unsigned int ui32TargetPeriod_us;
	unsigned int ui32BoostValue;
};

/* LOG_BUF_GET */
struct ged_bridge_in_logbufget {
	char acName[GED_LOG_BUF_NAME_LENGTH];
};

struct ged_bridge_out_logbufget {
	int eError;
	unsigned int hLogBuf;
};

/* LOG_BUF_WRITE */
struct ged_bridge_in_logbufwrite {
	unsigned int hLogBuf;
	int attrs;
	char acLogBuf[GED_BRIDGE_IN_LOGBUF_SIZE];
};

struct ged_bridge_out_logbufwrite {
	int eError;
};

/* LOG_BUF_RESET */
struct ged_bridge_in_logbufreset {
	unsigned int hLogBuf;
};

struct ged_bridge_out_logbufreset {
	int eError;
};

/* BOOST_GPU_FREQ */
struct ged_bridge_in_boostgpufreq {
	int eGPUFreqLevel;
};

struct ged_bridge_out_boostgpufreq {
	int eError;
};

/* MONITOR_3D_FENCE */
struct ged_bridge_in_monitor3dfence {
	int fd;
};

struct ged_bridge_out_monitor3dfence {
	int eError;
};

/* QUERY_INFO */
struct ged_bridge_in_query_info {
	int eType;
};

struct ged_bridge_out_query_info {
	__u64 retrieve;
};

/* NOTIFY_VSYNC */
struct ged_bridge_in_notify_vsync {
	int eType;
};

struct ged_bridge_out_notify_vsync {
	struct ged_dvfs_um_query_pack sQueryData;
	int eError;
};

/* DVFS_PROBE */
struct ged_bridge_in_dvfs_probe {
	int pid;
};

struct ged_bridge_out_dvfs_probe {
	int eError;
};

/* DVFS_UM_RETURN */
struct ged_bridge_in_dvfs_um_return {
	__u64 gpu_tar_freq;
	__u8 bFallback;
};

struct ged_bridge_out_dvfs_um_return {
	int eError;
};

/* EVENT_NOTIFY */
struct ged_bridge_in_event_notify {
	int eEvent;
	__u8 bSwitch;
};

struct ged_bridge_out_event_notify {
	int eError;
};

/* WAIT_HW_VSYNC */
struct ged_bridge_in_wait_hw_vsync {
	int tid;
};

struct ged_bridge_out_wait_hw_vsync {
	int eError;
};

/* QUERY_TARGET_FPS */
struct ged_bridge_in_query_target_fps {
	int pid;
	__u64 cid;
	int fenceFd;
};

struct ged_bridge_out_query_target_fps {
	int fps;
};

/* GPU_TIMESTAMP */
struct ged_bridge_in_gpu_timestamp {
	int pid;
	__u64 ullWnd;
	__s32 i32FrameID;
	int fence_fd;
	int QedBuffer_length;
	int isSF;
};

struct ged_bridge_out_gpu_timestamp {
	int eError;
	int is_ged_kpi_enabled;
};

/* GPU_HINT_TO_CPU */
struct ged_bridge_in_gpu_hint_to_cpu {
	__s32 i32BridgeFD;
	__s32 tid;
	__s32 hint;
};

struct ged_bridge_out_gpu_hint_to_cpu {
	int eError;
	__s32 boost_flag;
	__s32 boost_value;
};

/* HINT_FORCE_MDP */
struct ged_bridge_in_hint_force_mdp {
	__s32 i32BridgeFD;
	__s32 hint;
};

struct ged_bridge_out_hint_force_mdp {
	int eError;
	__s32 mdp_flag;
};

/* QUERY_DVFS_FREQ_PRED */
struct ged_bridge_in_query_dvfs_freq_pred {
	__s32 pid;
	__s32 hint;
};

struct ged_bridge_out_query_dvfs_freq_pred {
	int eError;
	int gpu_freq_cur;
	int gpu_freq_max;
	int gpu_freq_dvfs_pred;
};

/* QUERY_GPU_DVFS_INFO */
struct ged_bridge_in_query_gpu_dvfs_info {
	__s32 pid;
	__s32 hint;
	__s32 gift_ratio;
};

struct ged_bridge_out_query_gpu_dvfs_info {
	int eError;
	int gpu_freq_cur;
	int gpu_freq_max;
	int gpu_freq_dvfs_pred;
	int target_fps;
	int target_fps_margin;
	int eara_fps_margin;
	int gpu_time;
};

/* GE - gralloc_extra */
struct ged_bridge_in_ge_alloc {
	int region_num;
	__u32 region_sizes[];
};

struct ged_bridge_out_ge_alloc {
	int ge_fd;
	int eError;
};

struct ged_bridge_in_ge_get {
	int ge_fd;
	int region_id;
	int uint32_offset;
	int uint32_size;
};

struct ged_bridge_out_ge_get {
	int eError;
	__u32 data[];
};

struct ged_bridge_in_ge_set {
	int ge_fd;
	int region_id;
	int uint32_offset;
	int uint32_size;
	__u32 data[];
};

struct ged_bridge_out_ge_set {
	int eError;
};

struct ged_bridge_in_ge_info {
	int ge_fd;
};

struct ged_bridge_out_ge_info {
	__u64 unique_id;
	int eError;
};

/* GPU_TUNER_STATUS */
struct ged_bridge_in_gpu_tuner_status {
	char name[GPU_TUNER_BUF_NAME_LEN];
};

struct ged_bridge_out_gpu_tuner_status {
	int feature;
};

#endif /* GED_UAPI_A22_H */
