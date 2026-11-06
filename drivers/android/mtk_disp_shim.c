/*
 * MediaTek Display Manager Compatibility Shim Driver
 *
 * Provides /dev/mtk_disp_mgr compatibility for stock MediaTek HWComposer
 * and display HAL services on modern Linux kernels.
 */

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#define DISP_IOCTL_MAGIC 'O'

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

struct disp_present_fence {
	unsigned int session_id;
	int present_fence_fd;
	unsigned int present_fence_index;
};

struct disp_caps_info {
	unsigned int output_mode;
	unsigned int output_pass;
	unsigned int max_layer_num;
};

static unsigned int g_vsync_cnt;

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

		config.session_id = 1;
		if (copy_to_user((void __user *)arg, &config, sizeof(config)))
			return -EFAULT;
		return 0;
	}

	case 202: /* DESTROY_SESSION */
	case 203: /* TRIGGER_SESSION */
	case 204: /* PREPARE_INPUT_BUFFER */
	case 205: /* PREPARE_OUTPUT_BUFFER */
	case 206: /* SET_INPUT_BUFFER */
	case 207: /* SET_OUTPUT_BUFFER */
	case 209: /* SET_SESSION_MODE */
	case 210: /* GET_SESSION_MODE */
	case 211: /* SET_SESSION_TYPE */
	case 212: /* GET_SESSION_TYPE */
	case 214: /* SET_MAX_LAYER_NUM */
	case 216: /* SET_VSYNC_FPS */
	case 220: /* INSERT_SESSION_BUFFERS */
	case 221: /* FRAME_CONFIG */
	case 222: /* QUERY_VALID_LAYER */
	case 223: /* SET_SCENARIO */
		return 0;

	case 208: { /* GET_SESSION_INFO */
		struct disp_session_info info;

		memset(&info, 0, sizeof(info));
		info.session_id = 1;
		info.maxLayerNum = 4;
		info.isHwVsyncAvailable = 1;
		info.displayWidth = 720;
		info.displayHeight = 1600;
		info.vsyncFPS = 90;
		info.physicalWidth = 68;
		info.physicalHeight = 152;
		info.physicalWidthUm = 68000;
		info.physicalHeightUm = 152000;
		info.density = 300;
		info.isConnected = 1;
		info.updateFPS = 9000;
		info.is_updateFPS_stable = 1;

		if (copy_to_user((void __user *)arg, &info, sizeof(info)))
			return -EFAULT;
		return 0;
	}

	case 213: { /* WAIT_FOR_VSYNC */
		struct disp_session_vsync_config vsync;

		if (copy_from_user(&vsync, (void __user *)arg, sizeof(vsync)))
			return -EFAULT;

		/* Pace frame delivery to target refresh (~90Hz) */
		usleep_range(11000, 11200);

		vsync.vsync_cnt = ++g_vsync_cnt;
		vsync.vsync_ts = ktime_get_ns();
		vsync.lcm_fps = 90;

		if (copy_to_user((void __user *)arg, &vsync, sizeof(vsync)))
			return -EFAULT;
		return 0;
	}

	case 215: { /* GET_VSYNC_FPS */
		unsigned int fps = 90;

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
		caps.max_layer_num = 4;

		if (copy_to_user((void __user *)arg, &caps, sizeof(caps)))
			return -EFAULT;
		return 0;
	}

	default:
		return 0;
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
