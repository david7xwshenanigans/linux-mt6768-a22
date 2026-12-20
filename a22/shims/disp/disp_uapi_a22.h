/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Stock SM-A225F (4.14.186, MT6768) display manager UAPI definitions.
 *
 * Sliced from:
 *   ref/stock-4.14/drivers/misc/mediatek/video/include/disp_session.h
 *   ref/stock-4.14/drivers/misc/mediatek/video/include/mtkfb.h (AOD mode)
 *
 * Only genuine display_hwc_drm ('O' magic) commands are defined here.
 * Unrelated 'O' collisions (SMI/BWC, camera/acdk, META, factory) are
 * intentionally excluded so mtk_shim_core traps them.
 */

#ifndef _DISP_UAPI_A22_H
#define _DISP_UAPI_A22_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define A22_DISP_DEVICE_NAME	"mtk_disp_mgr"

/* SM-A225F panel baseline: 6.4" HD+ 720x1600 @ 60 Hz */
#define A22_DISP_WIDTH		720U
#define A22_DISP_HEIGHT		1600U
#define A22_DISP_VSYNC_FPS	60U
#define A22_DISP_UPDATE_FPS	6000U	/* real_fps * 100 */
#define A22_DISP_MAX_LAYERS	4U
#define A22_DISP_PHYS_W_MM	68U
#define A22_DISP_PHYS_H_MM	152U
#define A22_DISP_PHYS_W_UM	68000U
#define A22_DISP_PHYS_H_UM	152000U
#define A22_DISP_DENSITY	300U

#define DISP_NO_ION_FD		((int)(~0U >> 1))
#define DISP_NO_USE_LAYER_ID	((int)(~0U >> 1))

#define MAKE_DISP_FORMAT_ID(id, bpp)	(((id) << 8) | (bpp))
#define DISP_SESSION_MODE(id)		(((id) >> 24) & 0xffU)
#define DISP_SESSION_TYPE(id)		(((id) >> 16) & 0xffU)
#define DISP_SESSION_DEV(id)		((id) & 0xffU)
#define MAKE_DISP_SESSION(type, dev)	((unsigned int)(((type) << 16) | (dev)))

#define RSZ_RES_LIST_NUM	8
#define MULTI_CONFIG_NUM	2
#define A22_DISP_MAX_INPUT_CFG	12

enum DISP_IF_TYPE {
	DISP_IF_TYPE_DBI = 0,
	DISP_IF_TYPE_DPI,
	DISP_IF_TYPE_DSI0,
	DISP_IF_TYPE_DSI1,
	DISP_IF_TYPE_DSIDUAL,
	DISP_IF_HDMI = 7,
	DISP_IF_HDMI_SMARTBOOK,
	DISP_IF_MHL,
	DISP_IF_EPD,
	DISP_IF_SLIMPORT,
};

enum DISP_IF_MODE {
	DISP_IF_MODE_VIDEO = 0,
	DISP_IF_MODE_COMMAND,
};

enum DISP_ORIENTATION {
	DISP_ORIENTATION_0 = 0,
	DISP_ORIENTATION_90 = 1,
	DISP_ORIENTATION_180 = 2,
	DISP_ORIENTATION_270 = 3,
};

enum DISP_FORMAT {
	DISP_FORMAT_UNKNOWN = 0,
	DISP_FORMAT_RGB565 = MAKE_DISP_FORMAT_ID(1, 2),
	DISP_FORMAT_RGB888 = MAKE_DISP_FORMAT_ID(2, 3),
	DISP_FORMAT_BGR888 = MAKE_DISP_FORMAT_ID(3, 3),
	DISP_FORMAT_ARGB8888 = MAKE_DISP_FORMAT_ID(4, 4),
	DISP_FORMAT_ABGR8888 = MAKE_DISP_FORMAT_ID(5, 4),
	DISP_FORMAT_RGBA8888 = MAKE_DISP_FORMAT_ID(6, 4),
	DISP_FORMAT_BGRA8888 = MAKE_DISP_FORMAT_ID(7, 4),
	DISP_FORMAT_YUV422 = MAKE_DISP_FORMAT_ID(8, 2),
	DISP_FORMAT_XRGB8888 = MAKE_DISP_FORMAT_ID(9, 4),
	DISP_FORMAT_XBGR8888 = MAKE_DISP_FORMAT_ID(10, 4),
	DISP_FORMAT_RGBX8888 = MAKE_DISP_FORMAT_ID(11, 4),
	DISP_FORMAT_BGRX8888 = MAKE_DISP_FORMAT_ID(12, 4),
	DISP_FORMAT_UYVY = MAKE_DISP_FORMAT_ID(13, 2),
	DISP_FORMAT_YUV420_P = MAKE_DISP_FORMAT_ID(14, 2),
	DISP_FORMAT_YV12 = MAKE_DISP_FORMAT_ID(16, 1),
	DISP_FORMAT_PARGB8888 = MAKE_DISP_FORMAT_ID(17, 4),
	DISP_FORMAT_PABGR8888 = MAKE_DISP_FORMAT_ID(18, 4),
	DISP_FORMAT_PRGBA8888 = MAKE_DISP_FORMAT_ID(19, 4),
	DISP_FORMAT_PBGRA8888 = MAKE_DISP_FORMAT_ID(20, 4),
	DISP_FORMAT_DIM = MAKE_DISP_FORMAT_ID(21, 0),
	DISP_FORMAT_RGBA1010102 = MAKE_DISP_FORMAT_ID(22, 4),
	DISP_FORMAT_PRGBA1010102 = MAKE_DISP_FORMAT_ID(23, 4),
	DISP_FORMAT_RGBA_FP16 = MAKE_DISP_FORMAT_ID(24, 8),
	DISP_FORMAT_PRGBA_FP16 = MAKE_DISP_FORMAT_ID(25, 8),
	DISP_FORMAT_NUM = MAKE_DISP_FORMAT_ID(26, 0),
	DISP_FORMAT_BPP_MASK = 0xFF,
};

enum DISP_LAYER_TYPE {
	DISP_LAYER_2D = 0,
	DISP_LAYER_3D_SBS_0 = 0x1,
	DISP_LAYER_3D_SBS_90 = 0x2,
	DISP_LAYER_3D_SBS_180 = 0x3,
	DISP_LAYER_3D_SBS_270 = 0x4,
	DISP_LAYER_3D_TAB_0 = 0x10,
	DISP_LAYER_3D_TAB_90 = 0x20,
	DISP_LAYER_3D_TAB_180 = 0x30,
	DISP_LAYER_3D_TAB_270 = 0x40,
};

enum DISP_BUFFER_TYPE {
	DISP_NORMAL_BUFFER = 0,
	DISP_PROTECT_BUFFER = 1,
	DISP_SECURE_BUFFER = 2,
	DISP_SECURE_BUFFER_SHIFT = 0x10002,
};

enum DISP_BUFFER_SOURCE {
	DISP_BUFFER_ION = 0,
	DISP_BUFFER_ALPHA = 1,
	DISP_BUFFER_MVA = 2,
};

enum DISP_ALPHA_TYPE {
	DISP_ALPHA_ONE = 0,
	DISP_ALPHA_SRC = 1,
	DISP_ALPHA_SRC_INVERT = 2,
	DISP_ALPHA_INVALID = 3,
};

enum DISP_SESSION_TYPE {
	DISP_SESSION_PRIMARY = 1,
	DISP_SESSION_EXTERNAL = 2,
	DISP_SESSION_MEMORY = 3,
};

enum DISP_YUV_RANGE_ENUM {
	DISP_YUV_BT601_FULL = 0,
	DISP_YUV_BT601 = 1,
	DISP_YUV_BT709 = 2,
};

enum DISP_MODE {
	DISP_INVALID_SESSION_MODE = 0,
	DISP_SESSION_DIRECT_LINK_MODE = 1,
	DISP_SESSION_DECOUPLE_MODE = 2,
	DISP_SESSION_DIRECT_LINK_MIRROR_MODE = 3,
	DISP_SESSION_DECOUPLE_MIRROR_MODE = 4,
	DISP_SESSION_RDMA_MODE,
	DISP_SESSION_DUAL_DIRECT_LINK_MODE,
	DISP_SESSION_DUAL_DECOUPLE_MODE,
	DISP_SESSION_DUAL_RDMA_MODE,
	DISP_SESSION_TRIPLE_DIRECT_LINK_MODE,
	DISP_SESSION_MODE_NUM,
};

enum DISP_SESSION_USER {
	SESSION_USER_INVALID = -1,
	SESSION_USER_HWC = 0,
	SESSION_USER_GUIEXT = 1,
	SESSION_USER_AEE = 2,
	SESSION_USER_PANDISP = 3,
	SESSION_USER_CNT,
};

enum DISP_DC_TYPE {
	DISP_OUTPUT_UNKNOWN = 0,
	DISP_OUTPUT_MEMORY = 1,
	DISP_OUTPUT_DECOUPLE = 2,
};

enum EXTD_TRIGGER_MODE {
	TRIGGER_NORMAL = 0,
	TRIGGER_SUSPEND,
	TRIGGER_RESUME,
	TRIGGER_MODE_MAX_NUM,
};

enum DISP_CAP_OUTPUT_MODE {
	DISP_OUTPUT_CAP_DIRECT_LINK = 0,
	DISP_OUTPUT_CAP_DECOUPLE,
	DISP_OUTPUT_CAP_SWITCHABLE,
};

enum DISP_CAP_OUTPUT_PASS {
	DISP_OUTPUT_CAP_SINGLE_PASS = 0,
	DISP_OUTPUT_CAP_MULTI_PASS,
};

enum DISP_SCENARIO {
	DISP_SCENARIO_NORMAL = 0,
	DISP_SCENARIO_SELF_REFRESH,
	DISP_SCENARIO_FORCE_DC,
	DISP_SCENARIO_NUM,
};

enum DISP_SELF_REFRESH_TYPE {
	WAIT_FOR_REFRESH = 0,
	REFRESH_FOR_ANTI_LATENCY2,
	REFRESH_FOR_SWITCH_DECOUPLE,
	REFRESH_FOR_SWITCH_DECOUPLE_MIRROR,
	REFRESH_FOR_IDLE,
	REFRESH_TYPE_NUM,
};

enum mtkfb_aod_power_mode {
	MTKFB_AOD_DOZE = 0,
	MTKFB_AOD_DOZE_SUSPEND,
	MTKFB_AOD_POWER_MODE_ERROR,
};

struct disp_session_config {
	enum DISP_SESSION_TYPE type;
	unsigned int device_id;
	enum DISP_MODE mode;
	unsigned int session_id;
	enum DISP_SESSION_USER user;
	unsigned int present_fence_idx;
	enum DISP_DC_TYPE dc_type;
	int need_merge;
	enum EXTD_TRIGGER_MODE tigger_mode;
};

struct disp_session_vsync_config {
	unsigned int session_id;
	unsigned int vsync_cnt;
	unsigned long long vsync_ts;
	int lcm_fps;
};

struct disp_input_config {
	void *src_base_addr;
	void *src_phy_addr;
	enum DISP_BUFFER_SOURCE buffer_source;
	enum DISP_BUFFER_TYPE security;
	enum DISP_FORMAT src_fmt;
	enum DISP_ALPHA_TYPE src_alpha;
	enum DISP_ALPHA_TYPE dst_alpha;
	enum DISP_YUV_RANGE_ENUM yuv_range;
	int dataspace;

	enum DISP_ORIENTATION layer_rotation;
	enum DISP_LAYER_TYPE layer_type;
	enum DISP_ORIENTATION video_rotation;

	__u32 next_buff_idx;
	int src_fence_fd;
	void *src_fence_struct;

	__u32 src_color_key;
	__u32 frm_sequence;
	__u32 dim_color;

	void *dirty_roi_addr;
	__u16 dirty_roi_num;

	__u16 src_v_pitch;
	__u16 src_pitch;
	__u16 src_offset_x, src_offset_y;
	__u16 src_width, src_height;
	__u16 tgt_offset_x, tgt_offset_y;
	__u16 tgt_width, tgt_height;

	__u8 alpha_enable;
	__u8 alpha;
	__u8 sur_aen;
	__u8 src_use_color_key;
	__u8 layer_id;
	__u8 layer_enable;
	__u8 src_direct_link;

	__u8 isTdshp;
	__u8 identity;
	__u8 connected_type;
	__s8 ext_sel_layer;

	__u8 compress;
};

struct disp_output_config {
	void *va;
	void *pa;
	enum DISP_FORMAT fmt;
	unsigned int x;
	unsigned int y;
	unsigned int width;
	unsigned int height;
	unsigned int pitch;
	unsigned int pitchUV;
	enum DISP_BUFFER_TYPE security;
	unsigned int buff_idx;
	unsigned int interface_idx;
	int src_fence_fd;
	void *src_fence_struct;
	unsigned int frm_sequence;
};

struct disp_ccorr_config {
	__u8 is_dirty;
	int mode;
	int color_matrix[16];
	__u8 featureFlag;
};

struct disp_session_input_config {
	enum DISP_SESSION_USER setter;
	unsigned int session_id;
	unsigned int config_layer_num;
	struct disp_input_config config[A22_DISP_MAX_INPUT_CFG];
	struct disp_ccorr_config ccorr_config;
};

struct disp_session_output_config {
	unsigned int session_id;
	struct disp_output_config config;
};

struct disp_session_layer_num_config {
	unsigned int session_id;
	unsigned int max_layer_num;
};

struct disp_session_info {
	unsigned int session_id;
	unsigned int maxLayerNum;
	unsigned int isHwVsyncAvailable;
	enum DISP_IF_TYPE displayType;
	unsigned int displayWidth;
	unsigned int displayHeight;
	unsigned int displayFormat;
	enum DISP_IF_MODE displayMode;
	unsigned int vsyncFPS;
	unsigned int physicalWidth;
	unsigned int physicalHeight;
	unsigned int physicalWidthUm;
	unsigned int physicalHeightUm;
	unsigned int density;
	unsigned int isConnected;
	unsigned int isHDCPSupported;
	unsigned int isOVLDisabled;
	unsigned int is3DSupport;
	unsigned int const_layer_num;
	unsigned int updateFPS;
	unsigned int is_updateFPS_stable;
};

struct disp_buffer_info {
	unsigned int session_id;
	unsigned int layer_id;
	unsigned int layer_en;
	int ion_fd;
	unsigned int cache_sync;
	unsigned int index;
	int fence_fd;
	unsigned int interface_index;
	int interface_fence_fd;
};

struct disp_present_fence {
	unsigned int session_id;
	int present_fence_fd;
	unsigned int present_fence_index;
};

struct disp_caps_info {
	enum DISP_CAP_OUTPUT_MODE output_mode;
	enum DISP_CAP_OUTPUT_PASS output_pass;
	unsigned int max_layer_num;
	unsigned int disp_feature;
	int is_support_frame_cfg_ioctl;
	int is_output_rotated;
	int lcm_degree;
	unsigned int rsz_in_res_list[RSZ_RES_LIST_NUM][3];
	unsigned int rsz_list_length;
	unsigned int rsz_in_max[2];
	int is_support_three_session;
	int lcm_color_mode;
	unsigned int max_luminance;
	unsigned int average_luminance;
	unsigned int min_luminance;
};

struct disp_session_buf_info {
	unsigned int session_id;
	unsigned int buf_hnd[3];
};

struct layer_config {
	unsigned int ovl_id;
	enum DISP_FORMAT src_fmt;
	int dataspace;
	unsigned int dst_offset_x, dst_offset_y;
	unsigned int dst_width, dst_height;
	int ext_sel_layer;
	unsigned int src_offset_x, src_offset_y;
	unsigned int src_width, src_height;
	unsigned int layer_caps;
	unsigned int clip;
	__u8 compress;
};

struct disp_layer_info {
	struct layer_config *input_config[2];
	int disp_mode[2];
	int layer_num[2];
	int gles_head[2];
	int gles_tail[2];
	int hrt_num;
	int res_idx;
	unsigned int hrt_weight;
	unsigned int hrt_idx;
	int active_config_id[2];
};

struct disp_scenario_config_t {
	unsigned int session_id;
	unsigned int scenario;
};

struct dyn_config_info {
	unsigned int vsyncFPS;
	unsigned int vact_timing_fps;
	unsigned int width;
	unsigned int height;
};

struct multi_configs {
	unsigned int config_num;
	struct dyn_config_info dyn_cfgs[MULTI_CONFIG_NUM];
};

#define DISP_IOW(num, dtype)	_IOW('O', num, dtype)
#define DISP_IOR(num, dtype)	_IOR('O', num, dtype)

#define DISP_IOCTL_CREATE_SESSION \
	DISP_IOW(201, struct disp_session_config)
#define DISP_IOCTL_DESTROY_SESSION \
	DISP_IOW(202, struct disp_session_config)
#define DISP_IOCTL_TRIGGER_SESSION \
	DISP_IOW(203, struct disp_session_config)
#define DISP_IOCTL_PREPARE_INPUT_BUFFER \
	DISP_IOW(204, struct disp_buffer_info)
#define DISP_IOCTL_PREPARE_OUTPUT_BUFFER \
	DISP_IOW(205, struct disp_buffer_info)
#define DISP_IOCTL_SET_INPUT_BUFFER \
	DISP_IOW(206, struct disp_session_input_config)
#define DISP_IOCTL_SET_OUTPUT_BUFFER \
	DISP_IOW(207, struct disp_session_output_config)
#define DISP_IOCTL_GET_SESSION_INFO \
	DISP_IOW(208, struct disp_session_info)
#define DISP_IOCTL_SET_SESSION_MODE \
	DISP_IOW(209, struct disp_session_config)
#define DISP_IOCTL_GET_SESSION_MODE \
	DISP_IOW(210, struct disp_session_config)
#define DISP_IOCTL_SET_SESSION_TYPE \
	DISP_IOW(211, struct disp_session_config)
#define DISP_IOCTL_GET_SESSION_TYPE \
	DISP_IOW(212, struct disp_session_config)
#define DISP_IOCTL_WAIT_FOR_VSYNC \
	DISP_IOW(213, struct disp_session_vsync_config)
#define DISP_IOCTL_SET_MAX_LAYER_NUM \
	DISP_IOW(214, struct disp_session_layer_num_config)
#define DISP_IOCTL_GET_VSYNC_FPS \
	DISP_IOW(215, unsigned int)
#define DISP_IOCTL_SET_VSYNC_FPS \
	DISP_IOW(216, unsigned int)
#define DISP_IOCTL_GET_PRESENT_FENCE \
	DISP_IOW(217, struct disp_present_fence)
#define DISP_IOCTL_GET_IS_DRIVER_SUSPEND \
	DISP_IOW(218, unsigned int)
#define DISP_IOCTL_GET_DISPLAY_CAPS \
	DISP_IOW(219, struct disp_caps_info)
#define DISP_IOCTL_INSERT_SESSION_BUFFERS \
	DISP_IOW(220, struct disp_session_buf_info)
#define DISP_IOCTL_FRAME_CONFIG \
	DISP_IOW(221, struct disp_session_output_config)
#define DISP_IOCTL_QUERY_VALID_LAYER \
	DISP_IOW(222, struct disp_layer_info)
#define DISP_IOCTL_SET_SCENARIO \
	DISP_IOW(223, struct disp_scenario_config_t)
#define DISP_IOCTL_WAIT_ALL_JOBS_DONE \
	DISP_IOW(224, unsigned int)
#define DISP_IOCTL_SCREEN_FREEZE \
	DISP_IOW(225, unsigned int)
#define DISP_IOCTL_GET_UT_RESULT \
	DISP_IOW(226, unsigned int)
#define DISP_IOCTL_WAIT_DISP_SELF_REFRESH \
	DISP_IOW(227, unsigned int)
#define DISP_IOCTL_WAIT_FPS_CHANGE \
	DISP_IOW(228, unsigned int)
#define DISP_IOCTL_TOUCH_HINT \
	DISP_IOW(229, unsigned int)
#define DISP_IOCTL_GET_SUPPORTED_FPS \
	DISP_IOW(230, unsigned int)
#define DISP_IOCTL_GET_MULTI_CONFIGS \
	DISP_IOR(231, struct multi_configs)

/* Used by hwcomposer.mt6768.so (mtkfb.h:81, does not collide with SMI 'O' 28) */
#define MTKFB_SET_AOD_POWER_MODE \
	DISP_IOW(28, unsigned int)

#endif /* _DISP_UAPI_A22_H */
