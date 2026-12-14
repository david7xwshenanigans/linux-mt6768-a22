/*
 * MediaTek Display Manager Compatibility Shim Driver
 *
 * Provides /dev/mtk_disp_mgr compatibility for stock MediaTek HWComposer
 * and display HAL services on modern Linux kernels, matching the exact
 * struct layouts and session-ID encoding of MT6768 disp_session.h.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#define DISP_IOCTL_MAGIC	'O'

#define DISP_SESSION_PRIMARY	1
#define DISP_IF_TYPE_DSI0	2
#define DISP_IF_FORMAT_RGB888	2
#define DISP_IF_MODE_COMMAND	1
#define DISP_SESSION_DIRECT_LINK_MODE 1
#define RSZ_RES_LIST_NUM	8
#define MULTI_CONFIG_NUM	2

#define MAKE_DISP_SESSION(type, dev)	(((unsigned int)(type) << 16) | ((dev) & 0xff))
#define DISP_SESSION_TYPE(id)		(((id) >> 16) & 0xff)

struct disp_session_config {
	unsigned int type;
	unsigned int device_id;
	unsigned int mode;
	unsigned int session_id;
	int user;
	unsigned int present_fence_idx;
	unsigned int dc_type;
	int need_merge;
	unsigned int trigger_mode;
};

struct disp_session_vsync_config {
	unsigned int session_id;
	unsigned int vsync_cnt;
	unsigned long long vsync_ts;
	int lcm_fps;
};

struct disp_session_info {
	unsigned int session_id;
	unsigned int maxLayerNum;
	unsigned int isHwVsyncAvailable;
	unsigned int displayType;
	unsigned int displayWidth;
	unsigned int displayHeight;
	unsigned int displayFormat;
	unsigned int displayMode;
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
	unsigned int output_mode;
	unsigned int output_pass;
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

static atomic_t g_vsync_cnt = ATOMIC_INIT(0);
static atomic_t g_buf_idx = ATOMIC_INIT(0);

static long mtk_disp_shim_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	unsigned int nr;

	if (_IOC_TYPE(cmd) != DISP_IOCTL_MAGIC)
		return -ENOTTY;

	nr = _IOC_NR(cmd);
	switch (nr) {
	case 201: { /* CREATE_SESSION */
		struct disp_session_config config;

		if (copy_from_user(&config, (void __user *)arg, sizeof(config)))
			return -EFAULT;

		if (!config.type)
			config.type = DISP_SESSION_PRIMARY;
		config.session_id = MAKE_DISP_SESSION(config.type, config.device_id);
		if (!config.mode)
			config.mode = DISP_SESSION_DIRECT_LINK_MODE;
		if (copy_to_user((void __user *)arg, &config, sizeof(config)))
			return -EFAULT;
		return 0;
	}

	case 202: /* DESTROY_SESSION */
	case 203: /* TRIGGER_SESSION */
	case 206: /* SET_INPUT_BUFFER */
	case 207: /* SET_OUTPUT_BUFFER */
	case 209: /* SET_SESSION_MODE */
	case 211: /* SET_SESSION_TYPE */
	case 214: /* SET_MAX_LAYER_NUM */
	case 216: /* SET_VSYNC_FPS */
	case 220: /* INSERT_SESSION_BUFFERS */
	case 221: /* FRAME_CONFIG */
	case 222: /* QUERY_VALID_LAYER */
	case 223: /* SET_SCENARIO */
	case 224: /* WAIT_ALL_JOBS_DONE */
	case 225: /* SCREEN_FREEZE */
	case 229: /* TOUCH_HINT */
		return 0;

	case 204: /* PREPARE_INPUT_BUFFER */
	case 205: { /* PREPARE_OUTPUT_BUFFER */
		struct disp_buffer_info buf;

		if (copy_from_user(&buf, (void __user *)arg, sizeof(buf)))
			return -EFAULT;

		buf.index = atomic_inc_return(&g_buf_idx);
		buf.fence_fd = -1;
		buf.interface_index = 0;
		buf.interface_fence_fd = -1;

		if (copy_to_user((void __user *)arg, &buf, sizeof(buf)))
			return -EFAULT;
		return 0;
	}

	case 208: { /* GET_SESSION_INFO */
		struct disp_session_info info;
		unsigned int req_sid;

		if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
			return -EFAULT;

		req_sid = info.session_id;
		memset(&info, 0, sizeof(info));
		info.session_id = req_sid ? req_sid : MAKE_DISP_SESSION(DISP_SESSION_PRIMARY, 0);
		info.maxLayerNum = 4;
		info.isHwVsyncAvailable = 1;
		info.displayType = DISP_IF_TYPE_DSI0;
		info.displayWidth = 720;
		info.displayHeight = 1600;
		info.displayFormat = DISP_IF_FORMAT_RGB888;
		info.displayMode = DISP_IF_MODE_COMMAND;
		info.vsyncFPS = 6000;
		info.physicalWidth = 68;
		info.physicalHeight = 152;
		info.physicalWidthUm = 68000;
		info.physicalHeightUm = 152000;
		info.density = 300;
		info.isConnected = (DISP_SESSION_TYPE(info.session_id) == DISP_SESSION_PRIMARY) ? 1 : 0;
		info.updateFPS = 6000;
		info.is_updateFPS_stable = 1;

		if (copy_to_user((void __user *)arg, &info, sizeof(info)))
			return -EFAULT;
		return 0;
	}

	case 210: /* GET_SESSION_MODE */
	case 212: { /* GET_SESSION_TYPE */
		struct disp_session_config config;

		if (copy_from_user(&config, (void __user *)arg, sizeof(config)))
			return -EFAULT;

		config.mode = DISP_SESSION_DIRECT_LINK_MODE;
		config.type = DISP_SESSION_TYPE(config.session_id) ?: DISP_SESSION_PRIMARY;
		if (copy_to_user((void __user *)arg, &config, sizeof(config)))
			return -EFAULT;
		return 0;
	}

	case 213: { /* WAIT_FOR_VSYNC */
		struct disp_session_vsync_config vsync;

		if (copy_from_user(&vsync, (void __user *)arg, sizeof(vsync)))
			return -EFAULT;

		/* Pace frame delivery to 60Hz (~16.6ms) */
		usleep_range(16500, 16700);

		vsync.vsync_cnt = atomic_inc_return(&g_vsync_cnt);
		vsync.vsync_ts = ktime_get_ns();
		vsync.lcm_fps = 6000;

		if (copy_to_user((void __user *)arg, &vsync, sizeof(vsync)))
			return -EFAULT;
		return 0;
	}

	case 215: { /* GET_VSYNC_FPS */
		unsigned int fps = 6000;

		if (copy_to_user((void __user *)arg, &fps, sizeof(fps)))
			return -EFAULT;
		return 0;
	}

	case 217: { /* GET_PRESENT_FENCE */
		struct disp_present_fence fence;

		if (copy_from_user(&fence, (void __user *)arg, sizeof(fence)))
			return -EFAULT;

		fence.present_fence_fd = -1;
		fence.present_fence_index = 0;

		if (copy_to_user((void __user *)arg, &fence, sizeof(fence)))
			return -EFAULT;
		return 0;
	}

	case 218: { /* GET_IS_DRIVER_SUSPEND */
		unsigned int suspend = 0;

		if (copy_to_user((void __user *)arg, &suspend, sizeof(suspend)))
			return -EFAULT;
		return 0;
	}

	case 219: { /* GET_DISPLAY_CAPS */
		struct disp_caps_info caps;

		memset(&caps, 0, sizeof(caps));
		caps.output_mode = 0; /* DIRECT_LINK */
		caps.output_pass = 0; /* SINGLE_PASS */
		caps.max_layer_num = 4;
		caps.is_support_frame_cfg_ioctl = 1;
		caps.rsz_in_max[0] = 720;
		caps.rsz_in_max[1] = 1600;

		if (copy_to_user((void __user *)arg, &caps, sizeof(caps)))
			return -EFAULT;
		return 0;
	}

	case 231: { /* GET_MULTI_CONFIGS */
		struct multi_configs cfgs;

		memset(&cfgs, 0, sizeof(cfgs));
		cfgs.config_num = 2;
		cfgs.dyn_cfgs[0].vsyncFPS = 6000;
		cfgs.dyn_cfgs[0].vact_timing_fps = 6000;
		cfgs.dyn_cfgs[0].width = 720;
		cfgs.dyn_cfgs[0].height = 1600;
		cfgs.dyn_cfgs[1].vsyncFPS = 9000;
		cfgs.dyn_cfgs[1].vact_timing_fps = 9000;
		cfgs.dyn_cfgs[1].width = 720;
		cfgs.dyn_cfgs[1].height = 1600;

		if (copy_to_user((void __user *)arg, &cfgs, sizeof(cfgs)))
			return -EFAULT;
		return 0;
	}

	default:
		return -ENOTTY;
	}
}

static const struct file_operations mtk_disp_shim_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= mtk_disp_shim_ioctl,
	.compat_ioctl	= mtk_disp_shim_ioctl,
};

static struct miscdevice mtk_disp_shim_misc = {
	.minor		= MISC_DYNAMIC_MINOR,
	.name		= "mtk_disp_mgr",
	.fops		= &mtk_disp_shim_fops,
};

static int __init mtk_disp_shim_init(void)
{
	int ret;

	ret = misc_register(&mtk_disp_shim_misc);
	if (ret) {
		pr_err("mtk_disp_shim: failed to register /dev/mtk_disp_mgr (%d)\n", ret);
		return ret;
	}

	pr_info("mtk_disp_shim: /dev/mtk_disp_mgr compatibility interface registered\n");
	return 0;
}

static void __exit mtk_disp_shim_exit(void)
{
	misc_deregister(&mtk_disp_shim_misc);
}

module_init(mtk_disp_shim_init);
module_exit(mtk_disp_shim_exit);

MODULE_AUTHOR("Zears14");
MODULE_DESCRIPTION("MediaTek Display Manager Compatibility Shim");
MODULE_LICENSE("GPL v2");
