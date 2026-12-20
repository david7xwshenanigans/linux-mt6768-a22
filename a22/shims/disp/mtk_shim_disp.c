// SPDX-License-Identifier: GPL-2.0-only
/*
 * Out-of-tree display manager ABI compatibility shim for SM-A225F (MT6768).
 *
 * Registers /dev/mtk_disp_mgr via mtk_shim_core and implements safe session,
 * fence, vsync, and 720x1600@60 panel query stubs for stock-4.14 DISP_IOCTL_*
 * commands ('O' magic, 201..231) plus MTKFB_SET_AOD_POWER_MODE.
 *
 * Unrelated 'O' ioctl collisions (SMI/BWC, camera/acdk, META, factory) and
 * unknown commands return -ENOIOCTLCMD so mtk_shim_core logs them in
 * /sys/kernel/mtk_shim/traps.
 *
 * compat_ioctl safety: mtk_shim_core routes compat_ioctl to the same handler.
 * Structs containing pointers (disp_session_input_config,
 * disp_session_output_config, disp_layer_info) have different sizes on ILP32
 * vs LP64, so 32-bit ioctl codes fail exact cmd matching and fall through to
 * -ENOIOCTLCMD safely without mis-parsing user pointers. Fixed-width structs
 * match on both arm64 and arm32 EABI.
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/xarray.h>

#include "disp_uapi_a22.h"
#include "mtk_shim_core.h"

#define A22_DISP_SUBSYS		"disp"
#define A22_DISP_VERSION	"0.1"
#define A22_DISP_MAX_SESSIONS	8
#define A22_DISP_MIN_FPS	1U
#define A22_DISP_MAX_FPS	240U
#define A22_DISP_MAX_LAYERS_CAP	12U

/* Gate 1: exact stock-4.14 ioctl size checks */
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_CREATE_SESSION,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_DESTROY_SESSION,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_TRIGGER_SESSION,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_PREPARE_INPUT_BUFFER,
			   struct disp_buffer_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_PREPARE_OUTPUT_BUFFER,
			   struct disp_buffer_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_INPUT_BUFFER,
			   struct disp_session_input_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_OUTPUT_BUFFER,
			   struct disp_session_output_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_SESSION_INFO,
			   struct disp_session_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_SESSION_MODE,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_SESSION_MODE,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_SESSION_TYPE,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_SESSION_TYPE,
			   struct disp_session_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_WAIT_FOR_VSYNC,
			   struct disp_session_vsync_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_MAX_LAYER_NUM,
			   struct disp_session_layer_num_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_VSYNC_FPS, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_VSYNC_FPS, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_PRESENT_FENCE,
			   struct disp_present_fence);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_IS_DRIVER_SUSPEND, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_DISPLAY_CAPS,
			   struct disp_caps_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_INSERT_SESSION_BUFFERS,
			   struct disp_session_buf_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_FRAME_CONFIG,
			   struct disp_session_output_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_QUERY_VALID_LAYER,
			   struct disp_layer_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SET_SCENARIO,
			   struct disp_scenario_config_t);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_WAIT_ALL_JOBS_DONE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_SCREEN_FREEZE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_UT_RESULT, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_WAIT_DISP_SELF_REFRESH, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_WAIT_FPS_CHANGE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_TOUCH_HINT, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_SUPPORTED_FPS, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(DISP_IOCTL_GET_MULTI_CONFIGS,
			   struct multi_configs);
MTK_SHIM_ASSERT_IOCTL_SIZE(MTKFB_SET_AOD_POWER_MODE, unsigned int);

/* Gate 1: cross-check exact command codes observed in slice 0x4f.md */
_Static_assert(DISP_IOCTL_CREATE_SESSION == 0x40244fc9U, "cmd 201 mismatch");
_Static_assert(DISP_IOCTL_DESTROY_SESSION == 0x40244fcaU, "cmd 202 mismatch");
_Static_assert(DISP_IOCTL_TRIGGER_SESSION == 0x40244fcbU, "cmd 203 mismatch");
_Static_assert(DISP_IOCTL_PREPARE_INPUT_BUFFER == 0x40244fccU, "cmd 204 mismatch");
_Static_assert(DISP_IOCTL_PREPARE_OUTPUT_BUFFER == 0x40244fcdU, "cmd 205 mismatch");
_Static_assert(DISP_IOCTL_SET_INPUT_BUFFER == 0x46c04fceU, "cmd 206 mismatch");
_Static_assert(DISP_IOCTL_SET_OUTPUT_BUFFER == 0x40584fcfU, "cmd 207 mismatch");
_Static_assert(DISP_IOCTL_GET_SESSION_INFO == 0x40544fd0U, "cmd 208 mismatch");
_Static_assert(DISP_IOCTL_SET_SESSION_MODE == 0x40244fd1U, "cmd 209 mismatch");
_Static_assert(DISP_IOCTL_WAIT_FOR_VSYNC == 0x40184fd5U, "cmd 213 mismatch");
_Static_assert(DISP_IOCTL_GET_PRESENT_FENCE == 0x400c4fd9U, "cmd 217 mismatch");
_Static_assert(DISP_IOCTL_GET_DISPLAY_CAPS == 0x409c4fdbU, "cmd 219 mismatch");
_Static_assert(DISP_IOCTL_FRAME_CONFIG == 0x40584fddU, "cmd 221 mismatch");
_Static_assert(DISP_IOCTL_QUERY_VALID_LAYER == 0x40484fdeU, "cmd 222 mismatch");
_Static_assert(DISP_IOCTL_WAIT_ALL_JOBS_DONE == 0x40044fe0U, "cmd 224 mismatch");
_Static_assert(DISP_IOCTL_WAIT_DISP_SELF_REFRESH == 0x40044fe3U, "cmd 227 mismatch");
_Static_assert(DISP_IOCTL_GET_MULTI_CONFIGS == 0x80244fe7U, "cmd 231 mismatch");
_Static_assert(MTKFB_SET_AOD_POWER_MODE == 0x40044f1cU, "cmd AOD 28 mismatch");

struct a22_disp_session {
	bool active;
	unsigned int session_id;
	enum DISP_SESSION_TYPE type;
	unsigned int device_id;
	enum DISP_MODE mode;
	enum DISP_SESSION_USER user;
	enum DISP_DC_TYPE dc_type;
	unsigned int max_layer_num;
	unsigned int scenario;
	unsigned int buf_idx;
	unsigned int present_fence_idx;
	unsigned int vsync_cnt;
	unsigned int refcount;
};

struct a22_disp_file {
	unsigned int refs[A22_DISP_MAX_SESSIONS];
};

static DEFINE_MUTEX(disp_lock);
static DEFINE_XARRAY(disp_files);
static struct a22_disp_session sessions[A22_DISP_MAX_SESSIONS];
static unsigned int global_vsync_fps = A22_DISP_VSYNC_FPS;
static unsigned int global_vsync_cnt;
static unsigned int global_present_fence_idx;
static unsigned int global_buf_idx;

static bool valid_session_type(unsigned int type)
{
	return type >= DISP_SESSION_PRIMARY && type <= DISP_SESSION_MEMORY;
}

static bool valid_session_id(unsigned int sid)
{
	return sid != 0 && valid_session_type(DISP_SESSION_TYPE(sid));
}

static int find_session_locked(unsigned int sid)
{
	int i;

	for (i = 0; i < A22_DISP_MAX_SESSIONS; i++) {
		if (sessions[i].active && sessions[i].session_id == sid)
			return i;
	}
	return -ENOENT;
}

static int alloc_session_slot_locked(void)
{
	int i;

	for (i = 0; i < A22_DISP_MAX_SESSIONS; i++) {
		if (!sessions[i].active)
			return i;
	}
	return -ENOSPC;
}

static void drop_session_ref_locked(int idx)
{
	if (idx < 0 || idx >= A22_DISP_MAX_SESSIONS)
		return;
	if (!sessions[idx].active || sessions[idx].refcount == 0)
		return;
	sessions[idx].refcount--;
	if (sessions[idx].refcount == 0)
		memset(&sessions[idx], 0, sizeof(sessions[idx]));
}

static void fill_default_session_info(struct disp_session_info *info,
				      unsigned int sid,
				      unsigned int max_layers,
				      unsigned int fps)
{
	unsigned int type = DISP_SESSION_TYPE(sid);

	memset(info, 0, sizeof(*info));
	info->session_id = sid;
	info->maxLayerNum = max_layers ? max_layers : A22_DISP_MAX_LAYERS;
	info->isHwVsyncAvailable = (type == DISP_SESSION_PRIMARY) ? 1U : 0U;
	info->displayType = DISP_IF_TYPE_DSI0;
	info->displayWidth = A22_DISP_WIDTH;
	info->displayHeight = A22_DISP_HEIGHT;
	info->displayFormat = DISP_FORMAT_RGBA8888;
	info->displayMode = DISP_IF_MODE_VIDEO;
	info->vsyncFPS = fps;
	info->physicalWidth = A22_DISP_PHYS_W_MM;
	info->physicalHeight = A22_DISP_PHYS_H_MM;
	info->physicalWidthUm = A22_DISP_PHYS_W_UM;
	info->physicalHeightUm = A22_DISP_PHYS_H_UM;
	info->density = A22_DISP_DENSITY;
	info->isConnected = (type == DISP_SESSION_EXTERNAL) ? 0U : 1U;
	info->isHDCPSupported = 0U;
	info->isOVLDisabled = 0U;
	info->is3DSupport = 0U;
	info->const_layer_num = 0U;
	info->updateFPS = fps * 100U;
	info->is_updateFPS_stable = 1U;
}

static int a22_disp_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct a22_disp_file *fstate;
	int ret;

	/* mtk_shim_core owns fops.owner, so pin this module directly. */
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;

	fstate = kzalloc(sizeof(*fstate), GFP_KERNEL);
	if (!fstate) {
		module_put(THIS_MODULE);
		return -ENOMEM;
	}

	ret = xa_insert(&disp_files, (unsigned long)filp, fstate, GFP_KERNEL);
	if (ret) {
		kfree(fstate);
		module_put(THIS_MODULE);
		return ret;
	}

	return 0;
}

static int a22_disp_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct a22_disp_file *fstate;
	int i;

	fstate = xa_erase(&disp_files, (unsigned long)filp);
	if (fstate) {
		mutex_lock(&disp_lock);
		for (i = 0; i < A22_DISP_MAX_SESSIONS; i++) {
			while (fstate->refs[i] > 0) {
				fstate->refs[i]--;
				drop_session_ref_locked(i);
			}
		}
		mutex_unlock(&disp_lock);
		kfree(fstate);
	}

	module_put(THIS_MODULE);
	return 0;
}

static long handle_create_session(struct file *filp, unsigned long arg)
{
	struct disp_session_config cfg;
	struct a22_disp_file *fstate;
	unsigned int sid;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_type((unsigned int)cfg.type) ||
	    cfg.device_id > 0xffU)
		return -EINVAL;

	if (cfg.mode != DISP_INVALID_SESSION_MODE &&
	    (unsigned int)cfg.mode >= DISP_SESSION_MODE_NUM)
		return -EINVAL;

	sid = MAKE_DISP_SESSION((unsigned int)cfg.type, cfg.device_id);

	mutex_lock(&disp_lock);
	fstate = xa_load(&disp_files, (unsigned long)filp);
	if (!fstate) {
		mutex_unlock(&disp_lock);
		return -EINVAL;
	}

	idx = find_session_locked(sid);
	if (idx < 0) {
		idx = alloc_session_slot_locked();
		if (idx < 0) {
			mutex_unlock(&disp_lock);
			return idx;
		}
		sessions[idx].active = true;
		sessions[idx].session_id = sid;
		sessions[idx].type = cfg.type;
		sessions[idx].device_id = cfg.device_id;
		sessions[idx].mode = (cfg.mode == DISP_INVALID_SESSION_MODE) ?
			DISP_SESSION_DIRECT_LINK_MODE : cfg.mode;
		sessions[idx].user = cfg.user;
		sessions[idx].dc_type = cfg.dc_type;
		sessions[idx].max_layer_num = A22_DISP_MAX_LAYERS;
		sessions[idx].scenario = DISP_SCENARIO_NORMAL;
		sessions[idx].refcount = 0;
	}

	sessions[idx].refcount++;
	fstate->refs[idx]++;

	cfg.session_id = sid;
	cfg.mode = sessions[idx].mode;
	cfg.present_fence_idx = sessions[idx].present_fence_idx;
	mutex_unlock(&disp_lock);

	if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg))) {
		mutex_lock(&disp_lock);
		fstate = xa_load(&disp_files, (unsigned long)filp);
		if (fstate && fstate->refs[idx] > 0) {
			fstate->refs[idx]--;
			drop_session_ref_locked(idx);
		}
		mutex_unlock(&disp_lock);
		return -EFAULT;
	}

	return 0;
}

static long handle_destroy_session(struct file *filp, unsigned long arg)
{
	struct disp_session_config cfg;
	struct a22_disp_file *fstate;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id))
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(cfg.session_id);
	if (idx < 0) {
		mutex_unlock(&disp_lock);
		return idx;
	}
	fstate = xa_load(&disp_files, (unsigned long)filp);
	if (!fstate || fstate->refs[idx] == 0) {
		mutex_unlock(&disp_lock);
		return -EPERM;
	}
	fstate->refs[idx]--;
	drop_session_ref_locked(idx);
	mutex_unlock(&disp_lock);

	return 0;
}

static long handle_trigger_session(unsigned long arg)
{
	struct disp_session_config cfg;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id))
		return -EINVAL;

	if ((unsigned int)cfg.tigger_mode >= TRIGGER_MODE_MAX_NUM)
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(cfg.session_id);
	if (idx >= 0) {
		sessions[idx].present_fence_idx++;
		cfg.present_fence_idx = sessions[idx].present_fence_idx;
	} else {
		global_present_fence_idx++;
		cfg.present_fence_idx = global_present_fence_idx;
	}
	mutex_unlock(&disp_lock);

	if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg)))
		return -EFAULT;

	return 0;
}

static long handle_prepare_buffer(unsigned long arg)
{
	struct disp_buffer_info info;
	unsigned int next_idx;
	int idx;

	if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
		return -EFAULT;

	if (!valid_session_id(info.session_id))
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(info.session_id);
	if (idx >= 0) {
		sessions[idx].buf_idx++;
		next_idx = sessions[idx].buf_idx;
	} else {
		global_buf_idx++;
		next_idx = global_buf_idx;
	}
	mutex_unlock(&disp_lock);

	/* Return safe no-fence sentinel (-1) so no sync_file fd is leaked. */
	info.index = next_idx;
	info.fence_fd = -1;
	info.interface_index = next_idx;
	info.interface_fence_fd = -1;

	if (copy_to_user((void __user *)arg, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static long handle_set_input_buffer(unsigned long arg)
{
	struct disp_session_input_config *cfg;
	long ret = 0;

	/* 1728 bytes: allocate on heap to avoid large kernel stack frames. */
	cfg = memdup_user((const void __user *)arg, sizeof(*cfg));
	if (IS_ERR(cfg))
		return PTR_ERR(cfg);

	if (!valid_session_id(cfg->session_id) ||
	    cfg->config_layer_num > A22_DISP_MAX_INPUT_CFG)
		ret = -EINVAL;

	kfree(cfg);
	return ret;
}

static long handle_set_output_buffer(unsigned long arg)
{
	struct disp_session_output_config cfg;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id))
		return -EINVAL;

	return 0;
}

static long handle_get_session_info(unsigned long arg)
{
	struct disp_session_info info;
	unsigned int sid;
	unsigned int max_layers = A22_DISP_MAX_LAYERS;
	unsigned int fps;
	int idx;

	if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
		return -EFAULT;

	sid = info.session_id;
	if (!valid_session_id(sid))
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(sid);
	if (idx >= 0)
		max_layers = sessions[idx].max_layer_num;
	fps = global_vsync_fps;
	mutex_unlock(&disp_lock);

	fill_default_session_info(&info, sid, max_layers, fps);

	if (copy_to_user((void __user *)arg, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static long handle_session_mode_type(unsigned int cmd, unsigned long arg)
{
	struct disp_session_config cfg;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id))
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(cfg.session_id);

	switch (cmd) {
	case DISP_IOCTL_SET_SESSION_MODE:
		if ((unsigned int)cfg.mode >= DISP_SESSION_MODE_NUM) {
			mutex_unlock(&disp_lock);
			return -EINVAL;
		}
		if (idx >= 0)
			sessions[idx].mode = cfg.mode;
		break;
	case DISP_IOCTL_GET_SESSION_MODE:
		cfg.mode = (idx >= 0) ? sessions[idx].mode :
			DISP_SESSION_DIRECT_LINK_MODE;
		break;
	case DISP_IOCTL_SET_SESSION_TYPE:
		if (!valid_session_type((unsigned int)cfg.type)) {
			mutex_unlock(&disp_lock);
			return -EINVAL;
		}
		if (idx >= 0)
			sessions[idx].type = cfg.type;
		break;
	case DISP_IOCTL_GET_SESSION_TYPE:
		cfg.type = (idx >= 0) ? sessions[idx].type :
			(enum DISP_SESSION_TYPE)DISP_SESSION_TYPE(cfg.session_id);
		break;
	default:
		mutex_unlock(&disp_lock);
		return -ENOIOCTLCMD;
	}
	mutex_unlock(&disp_lock);

	if (cmd == DISP_IOCTL_GET_SESSION_MODE ||
	    cmd == DISP_IOCTL_GET_SESSION_TYPE) {
		if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg)))
			return -EFAULT;
	}

	return 0;
}

static long handle_wait_for_vsync(unsigned long arg)
{
	struct disp_session_vsync_config cfg;
	unsigned int fps;
	unsigned int cnt;
	u64 now_ns;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id))
		return -EINVAL;

	now_ns = ktime_get_ns();

	mutex_lock(&disp_lock);
	fps = global_vsync_fps;
	idx = find_session_locked(cfg.session_id);
	if (idx >= 0) {
		sessions[idx].vsync_cnt++;
		cnt = sessions[idx].vsync_cnt;
	} else {
		global_vsync_cnt++;
		cnt = global_vsync_cnt;
	}
	mutex_unlock(&disp_lock);

	cfg.vsync_cnt = cnt;
	cfg.vsync_ts = now_ns;
	cfg.lcm_fps = (int)fps;

	if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg)))
		return -EFAULT;

	return 0;
}

static long handle_set_max_layer_num(unsigned long arg)
{
	struct disp_session_layer_num_config cfg;
	int idx;

	if (copy_from_user(&cfg, (void __user *)arg, sizeof(cfg)))
		return -EFAULT;

	if (!valid_session_id(cfg.session_id) ||
	    cfg.max_layer_num == 0 ||
	    cfg.max_layer_num > A22_DISP_MAX_LAYERS_CAP)
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(cfg.session_id);
	if (idx >= 0)
		sessions[idx].max_layer_num = cfg.max_layer_num;
	mutex_unlock(&disp_lock);

	return 0;
}

static long handle_get_present_fence(unsigned long arg)
{
	struct disp_present_fence pf;
	unsigned int next_idx;
	int idx;

	if (copy_from_user(&pf, (void __user *)arg, sizeof(pf)))
		return -EFAULT;

	if (!valid_session_id(pf.session_id))
		return -EINVAL;

	mutex_lock(&disp_lock);
	idx = find_session_locked(pf.session_id);
	if (idx >= 0) {
		sessions[idx].present_fence_idx++;
		next_idx = sessions[idx].present_fence_idx;
	} else {
		global_present_fence_idx++;
		next_idx = global_present_fence_idx;
	}
	mutex_unlock(&disp_lock);

	pf.present_fence_fd = -1;
	pf.present_fence_index = next_idx;

	if (copy_to_user((void __user *)arg, &pf, sizeof(pf)))
		return -EFAULT;

	return 0;
}

static long handle_get_display_caps(unsigned long arg)
{
	struct disp_caps_info caps;

	memset(&caps, 0, sizeof(caps));
	caps.output_mode = DISP_OUTPUT_CAP_DIRECT_LINK;
	caps.output_pass = DISP_OUTPUT_CAP_SINGLE_PASS;
	caps.max_layer_num = A22_DISP_MAX_LAYERS;
	caps.disp_feature = 0U;
	caps.is_support_frame_cfg_ioctl = 0;
	caps.is_output_rotated = 0;
	caps.lcm_degree = 0;
	caps.rsz_list_length = 1U;
	caps.rsz_in_res_list[0][0] = A22_DISP_WIDTH;
	caps.rsz_in_res_list[0][1] = A22_DISP_HEIGHT;
	caps.rsz_in_res_list[0][2] = 0U;
	caps.rsz_in_max[0] = A22_DISP_WIDTH;
	caps.rsz_in_max[1] = A22_DISP_HEIGHT;
	caps.is_support_three_session = 0;
	caps.lcm_color_mode = 0;
	caps.max_luminance = 500U;
	caps.average_luminance = 250U;
	caps.min_luminance = 2U;

	if (copy_to_user((void __user *)arg, &caps, sizeof(caps)))
		return -EFAULT;

	return 0;
}

static long handle_query_valid_layer(unsigned long arg)
{
	struct disp_layer_info info;
	int i;

	if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
		return -EFAULT;

	/* Never dereference info.input_config[] user pointers in stub mode. */
	info.hrt_num = 0;
	info.hrt_weight = 0U;
	info.hrt_idx = 0U;
	for (i = 0; i < 2; i++) {
		if (info.layer_num[i] < 0 || info.layer_num[i] > 32)
			return -EINVAL;
		if (info.layer_num[i] > 0) {
			info.gles_head[i] = 0;
			info.gles_tail[i] = info.layer_num[i] - 1;
		} else {
			info.gles_head[i] = -1;
			info.gles_tail[i] = -1;
		}
		info.disp_mode[i] = DISP_SESSION_DIRECT_LINK_MODE;
	}

	if (copy_to_user((void __user *)arg, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static long handle_get_multi_configs(unsigned long arg)
{
	struct multi_configs mc;
	unsigned int fps;

	mutex_lock(&disp_lock);
	fps = global_vsync_fps;
	mutex_unlock(&disp_lock);

	memset(&mc, 0, sizeof(mc));
	mc.config_num = 1U;
	mc.dyn_cfgs[0].vsyncFPS = fps;
	mc.dyn_cfgs[0].vact_timing_fps = fps;
	mc.dyn_cfgs[0].width = A22_DISP_WIDTH;
	mc.dyn_cfgs[0].height = A22_DISP_HEIGHT;

	if (copy_to_user((void __user *)arg, &mc, sizeof(mc)))
		return -EFAULT;

	return 0;
}

static long a22_disp_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			   unsigned int cmd, unsigned long arg)
{
	unsigned int val;
	struct disp_session_buf_info binfo;
	struct disp_scenario_config_t sc;
	int idx;

	switch (cmd) {
	case DISP_IOCTL_CREATE_SESSION:
		return handle_create_session(filp, arg);
	case DISP_IOCTL_DESTROY_SESSION:
		return handle_destroy_session(filp, arg);
	case DISP_IOCTL_TRIGGER_SESSION:
		return handle_trigger_session(arg);
	case DISP_IOCTL_PREPARE_INPUT_BUFFER:
	case DISP_IOCTL_PREPARE_OUTPUT_BUFFER:
		return handle_prepare_buffer(arg);
	case DISP_IOCTL_SET_INPUT_BUFFER:
		return handle_set_input_buffer(arg);
	case DISP_IOCTL_SET_OUTPUT_BUFFER:
	case DISP_IOCTL_FRAME_CONFIG:
		return handle_set_output_buffer(arg);
	case DISP_IOCTL_GET_SESSION_INFO:
		return handle_get_session_info(arg);
	case DISP_IOCTL_SET_SESSION_MODE:
	case DISP_IOCTL_GET_SESSION_MODE:
	case DISP_IOCTL_SET_SESSION_TYPE:
	case DISP_IOCTL_GET_SESSION_TYPE:
		return handle_session_mode_type(cmd, arg);
	case DISP_IOCTL_WAIT_FOR_VSYNC:
		return handle_wait_for_vsync(arg);
	case DISP_IOCTL_SET_MAX_LAYER_NUM:
		return handle_set_max_layer_num(arg);
	case DISP_IOCTL_GET_VSYNC_FPS:
		mutex_lock(&disp_lock);
		val = global_vsync_fps;
		mutex_unlock(&disp_lock);
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;
	case DISP_IOCTL_SET_VSYNC_FPS:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		if (val < A22_DISP_MIN_FPS || val > A22_DISP_MAX_FPS)
			return -EINVAL;
		mutex_lock(&disp_lock);
		global_vsync_fps = val;
		mutex_unlock(&disp_lock);
		return 0;
	case DISP_IOCTL_GET_PRESENT_FENCE:
		return handle_get_present_fence(arg);
	case DISP_IOCTL_GET_IS_DRIVER_SUSPEND:
	case DISP_IOCTL_GET_UT_RESULT:
		val = 0U;
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;
	case DISP_IOCTL_GET_DISPLAY_CAPS:
		return handle_get_display_caps(arg);
	case DISP_IOCTL_INSERT_SESSION_BUFFERS:
		if (copy_from_user(&binfo, (void __user *)arg, sizeof(binfo)))
			return -EFAULT;
		if (!valid_session_id(binfo.session_id))
			return -EINVAL;
		return 0;
	case DISP_IOCTL_QUERY_VALID_LAYER:
		return handle_query_valid_layer(arg);
	case DISP_IOCTL_SET_SCENARIO:
		if (copy_from_user(&sc, (void __user *)arg, sizeof(sc)))
			return -EFAULT;
		if (!valid_session_id(sc.session_id) ||
		    sc.scenario >= DISP_SCENARIO_NUM)
			return -EINVAL;
		mutex_lock(&disp_lock);
		idx = find_session_locked(sc.session_id);
		if (idx >= 0)
			sessions[idx].scenario = sc.scenario;
		mutex_unlock(&disp_lock);
		return 0;
	case DISP_IOCTL_WAIT_ALL_JOBS_DONE:
	case DISP_IOCTL_WAIT_FPS_CHANGE:
	case DISP_IOCTL_TOUCH_HINT:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		return 0;
	case DISP_IOCTL_SCREEN_FREEZE:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		return 0;
	case DISP_IOCTL_WAIT_DISP_SELF_REFRESH:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		if (val >= REFRESH_TYPE_NUM)
			return -EINVAL;
		return 0;
	case DISP_IOCTL_GET_SUPPORTED_FPS:
		val = A22_DISP_VSYNC_FPS;
		if (copy_to_user((void __user *)arg, &val, sizeof(val)))
			return -EFAULT;
		return 0;
	case DISP_IOCTL_GET_MULTI_CONFIGS:
		return handle_get_multi_configs(arg);
	case MTKFB_SET_AOD_POWER_MODE:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		if (val >= MTKFB_AOD_POWER_MODE_ERROR)
			return -EINVAL;
		return 0;
	default:
		/* Fall through to mtk_shim_core trap logging. */
		return -ENOIOCTLCMD;
	}
}

static struct mtk_shim_subsys disp_subsys = {
	.name = A22_DISP_SUBSYS,
	.version = A22_DISP_VERSION,
};

static struct mtk_shim_dev disp_dev = {
	.subsys = A22_DISP_SUBSYS,
	.dev_name = A22_DISP_DEVICE_NAME,
	.mode = 0666,
	.open = a22_disp_open,
	.release = a22_disp_release,
	.ioctl = a22_disp_ioctl,
};

static int __init mtk_shim_disp_init(void)
{
	int ret;

	ret = mtk_shim_register_subsys(&disp_subsys);
	if (ret)
		return ret;

	ret = mtk_shim_register_dev(&disp_dev);
	if (ret) {
		mtk_shim_unregister_subsys(&disp_subsys);
		return ret;
	}

	shim_info("disp shim ready (/dev/%s, %ux%u@%u)\n",
		  A22_DISP_DEVICE_NAME, A22_DISP_WIDTH, A22_DISP_HEIGHT,
		  A22_DISP_VSYNC_FPS);
	return 0;
}

static void __exit mtk_shim_disp_exit(void)
{
	mtk_shim_unregister_dev(&disp_dev);
	mtk_shim_unregister_subsys(&disp_subsys);
	xa_destroy(&disp_files);
	memset(sessions, 0, sizeof(sessions));
}

module_init(mtk_shim_disp_init);
module_exit(mtk_shim_disp_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("SM-A225F mainline ABI compat");
MODULE_DESCRIPTION("SM-A225F mtk_disp_mgr ABI compatibility shim");
