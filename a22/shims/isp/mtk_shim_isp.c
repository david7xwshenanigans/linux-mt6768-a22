// SPDX-License-Identifier: GPL-2.0-only
/*
 * mtk_shim_isp: Camera/ISP/Sensor/AF/EEPROM/FDVT/CCU ABI compatibility shim
 * for SM-A225F (MT6768).
 *
 * Registers miscdevices via mtk_shim_register_dev() for the primary camera
 * and ISP nodes referenced by the stock HAL and init scripts:
 *   /dev/camera-isp, /dev/kd_camera_hw, /dev/CAM_CAL_DRV,
 *   /dev/camera_eeprom, /dev/MAINAF, /dev/camera-dip, /dev/camera-dpe,
 *   /dev/camera-fdvt, /dev/ccu, /dev/camera-sysram, /dev/camera-pipemgr
 *
 * Hardware is offline in software-only bringup: query ioctls return safe
 * zeroed "no frames / no errors" status or -ENODEV ("no sensor / offline")
 * instead of faking frames. Unhandled commands return -ENOIOCTLCMD so
 * mtk_shim_core logs and traps them.
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include "mtk_shim_core.h"
#include "isp_uapi_a22.h"

#define ISP_SUBSYS_NAME		"isp"
#define ISP_SUBSYS_VERSION	"0.1"

/* Gate 1 ABI verification: struct sizes and exact stock-4.14 command codes */
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_RESET_BY_HWMODULE, unsigned long);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_DEBUG_FLAG, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_CUR_SOF, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_DMA_ERR, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_INT_ERR, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_DROP_FRAME, unsigned long);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_WAKELOCK_CTRL, unsigned long);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_FLUSH_IRQ_REQUEST, struct isp_wait_irq_struct);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_START_TIME, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_DFS_CTRL, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_VF_LOG, unsigned char *);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_GET_VSYNC_CNT, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_RESET_VSYNC_CNT, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(ISP_SET_PM_QOS, unsigned int);

MTK_SHIM_ASSERT_IOCTL_SIZE(KDIMGSENSORIOC_X_SET_MCLK_PLL,
			   struct acdk_sensor_mclk_struct);
MTK_SHIM_ASSERT_IOCTL_SIZE(CAM_CALIOC_G_READ, struct stcam_cal_info_struct);
MTK_SHIM_ASSERT_IOCTL_SIZE(AFIOC_T_MOVETO, __u32);
MTK_SHIM_ASSERT_IOCTL_SIZE(AFIOC_S_SETDRVNAME, struct staf_motor_name);
MTK_SHIM_ASSERT_IOCTL_SIZE(FDVT_IOC_G_WAITIRQ, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(FDVT_IOC_G_READ_FDREG_CMD, struct fdvt_reg_io);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCU_IOCTL_DEQUE_COMMAND, int);

_Static_assert(ISP_RESET_BY_HWMODULE == 0x40086b00U,
	       "ISP_RESET_BY_HWMODULE must match stock camera_isp.h");
_Static_assert(ISP_DEBUG_FLAG == 0x40086b08U,
	       "ISP_DEBUG_FLAG must match stock camera_isp.h");
_Static_assert(ISP_GET_CUR_SOF == 0xc0086b0fU,
	       "ISP_GET_CUR_SOF must match stock camera_isp.h");
_Static_assert(ISP_GET_DMA_ERR == 0xc0086b10U,
	       "ISP_GET_DMA_ERR must match stock camera_isp.h");
_Static_assert(ISP_GET_INT_ERR == 0x80086b11U,
	       "ISP_GET_INT_ERR must match stock camera_isp.h");
_Static_assert(ISP_GET_DROP_FRAME == 0xc0086b12U,
	       "ISP_GET_DROP_FRAME must match stock camera_isp.h");
_Static_assert(ISP_WAKELOCK_CTRL == 0xc0086b13U,
	       "ISP_WAKELOCK_CTRL must match stock camera_isp.h");
_Static_assert(ISP_FLUSH_IRQ_REQUEST == 0x40386b17U,
	       "ISP_FLUSH_IRQ_REQUEST must match stock camera_isp.h");
_Static_assert(ISP_GET_START_TIME == 0xc0086b18U,
	       "ISP_GET_START_TIME must match stock camera_isp.h");
_Static_assert(ISP_DFS_CTRL == 0xc0046b19U,
	       "ISP_DFS_CTRL must match stock camera_isp.h");
_Static_assert(ISP_VF_LOG == 0x40086b1dU,
	       "ISP_VF_LOG must match stock camera_isp.h");
_Static_assert(ISP_GET_VSYNC_CNT == 0xc0046b1eU,
	       "ISP_GET_VSYNC_CNT must match stock camera_isp.h");
_Static_assert(ISP_RESET_VSYNC_CNT == 0x40046b1fU,
	       "ISP_RESET_VSYNC_CNT must match stock camera_isp.h");
_Static_assert(ISP_SET_PM_QOS == 0xc0046b28U,
	       "ISP_SET_PM_QOS must match stock camera_isp.h");
_Static_assert(KDIMGSENSORIOC_X_SET_MCLK_PLL == 0xc00c693cU,
	       "KDIMGSENSORIOC_X_SET_MCLK_PLL must match stock kd_imgsensor.h");
_Static_assert(CAM_CALIOC_G_READ == 0xc0206901U,
	       "CAM_CALIOC_G_READ must match stock cam_cal.h");
_Static_assert(AFIOC_T_MOVETO == 0x40044101U,
	       "AFIOC_T_MOVETO must match stock lens_info.h");
_Static_assert(AFIOC_S_SETDRVNAME == 0x4020410aU,
	       "AFIOC_S_SETDRVNAME must match stock lens_info.h");
_Static_assert(FDVT_IOC_G_WAITIRQ == 0x80044e02U,
	       "FDVT_IOC_G_WAITIRQ must match stock camera_fdvt.h");
_Static_assert(FDVT_IOC_G_READ_FDREG_CMD == 0xc0184e04U,
	       "FDVT_IOC_G_READ_FDREG_CMD must match stock camera_fdvt.h");
_Static_assert(CCU_IOCTL_DEQUE_COMMAND == 0xc0046302U,
	       "CCU_IOCTL_DEQUE_COMMAND must match stock ccu_drv.h");

static int isp_dev_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;

	mtk_shim_trap_open(sdev->subsys, sdev->dev_name);
	return 0;
}

static int isp_dev_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	module_put(THIS_MODULE);
	return 0;
}

static long isp_camera_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			     unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case ISP_RESET_BY_HWMODULE: {
		unsigned int module = 0;

		if (copy_from_user(&module, uarg, sizeof(module)))
			return -EFAULT;
		return -ENODEV;
	}
	case ISP_DEBUG_FLAG: {
		unsigned int flag = 0;

		if (copy_from_user(&flag, uarg, sizeof(flag)))
			return -EFAULT;
		pr_debug(MTK_SHIM_PFX "isp: debug flag 0x%x\n", flag);
		return 0;
	}
	case ISP_GET_CUR_SOF: {
		unsigned int irq_type = 0;
		unsigned int zero = 0;

		if (copy_from_user(&irq_type, uarg, sizeof(irq_type)))
			return -EFAULT;
		if (irq_type >= ISP_IRQ_TYPE_AMOUNT)
			return -EFAULT;
		if (copy_to_user(uarg, &zero, sizeof(zero)))
			return -EFAULT;
		return 0;
	}
	case ISP_GET_DMA_ERR: {
		unsigned int irq_type = 0;
		unsigned int dma_err[ISP_CAM_DMA_MAX] = { 0 };

		if (copy_from_user(&irq_type, uarg, sizeof(irq_type)))
			return -EFAULT;
		if (irq_type >= ISP_IRQ_TYPE_AMOUNT)
			return -EFAULT;
		if (copy_to_user(uarg, dma_err, sizeof(dma_err)))
			return -EFAULT;
		return 0;
	}
	case ISP_GET_INT_ERR: {
		unsigned int int_err[ISP_IRQ_TYPE_AMOUNT] = { 0 };

		if (copy_to_user(uarg, int_err, sizeof(int_err)))
			return -EFAULT;
		return 0;
	}
	case ISP_GET_DROP_FRAME: {
		unsigned int irq_type = 0;
		unsigned int zero = 0;

		if (copy_from_user(&irq_type, uarg, sizeof(irq_type)))
			return -EFAULT;
		if (irq_type >= ISP_IRQ_TYPE_AMOUNT)
			return -EFAULT;
		if (copy_to_user(uarg, &zero, sizeof(zero)))
			return -EFAULT;
		return 0;
	}
	case ISP_WAKELOCK_CTRL: {
		unsigned int ctrl = 0;

		if (copy_from_user(&ctrl, uarg, sizeof(ctrl)))
			return -EFAULT;
		return 0;
	}
	case ISP_FLUSH_IRQ_REQUEST: {
		struct isp_wait_irq_struct irq_info;

		if (copy_from_user(&irq_info, uarg, sizeof(irq_info)))
			return -EFAULT;
		if (irq_info.Type >= ISP_IRQ_TYPE_AMOUNT)
			return -EFAULT;
		return 0;
	}
	case ISP_GET_START_TIME: {
		unsigned int req[3] = { 0 };

		if (copy_from_user(req, uarg, sizeof(req)))
			return -EFAULT;
		return -ENODEV;
	}
	case ISP_DFS_CTRL: {
		unsigned int ctrl = 0;

		if (copy_from_user(&ctrl, uarg, sizeof(ctrl)))
			return -EFAULT;
		return -ENODEV;
	}
	case ISP_VF_LOG: {
		unsigned int flags[2] = { 0 };

		if (copy_from_user(flags, uarg, sizeof(flags)))
			return -EFAULT;
		return 0;
	}
	case ISP_GET_VSYNC_CNT: {
		unsigned int irq_type = 0;
		unsigned int zero = 0;

		if (copy_from_user(&irq_type, uarg, sizeof(irq_type)))
			return -EFAULT;
		if (irq_type != ISP_IRQ_TYPE_INT_CAM_A_ST &&
		    irq_type != ISP_IRQ_TYPE_INT_CAM_B_ST)
			return -EFAULT;
		if (copy_to_user(uarg, &zero, sizeof(zero)))
			return -EFAULT;
		return 0;
	}
	case ISP_RESET_VSYNC_CNT:
	case ISP_SET_PM_QOS:
		return 0;
	default:
		return -ENOIOCTLCMD;
	}
}

static long isp_sensor_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			     unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case KDIMGSENSORIOC_X_SET_MCLK_PLL: {
		struct acdk_sensor_mclk_struct mclk;

		if (copy_from_user(&mclk, uarg, sizeof(mclk)))
			return -EFAULT;
		return -ENODEV;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static long isp_cam_cal_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			      unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case CAM_CALIOC_G_READ: {
		struct stcam_cal_info_struct info;

		if (copy_from_user(&info, uarg, sizeof(info)))
			return -EFAULT;
		return -ENODEV;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static long isp_af_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			 unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case AFIOC_T_MOVETO:
		return -ENODEV;
	case AFIOC_S_SETDRVNAME: {
		struct staf_motor_name name;

		if (copy_from_user(&name, uarg, sizeof(name)))
			return -EFAULT;
		return -ENODEV;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static long isp_fdvt_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			   unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case FDVT_IOC_G_WAITIRQ: {
		unsigned int status = 0;

		if (copy_to_user(uarg, &status, sizeof(status)))
			return -EFAULT;
		return -ENODEV;
	}
	case FDVT_IOC_G_READ_FDREG_CMD: {
		struct fdvt_reg_io reg_io;

		if (copy_from_user(&reg_io, uarg, sizeof(reg_io)))
			return -EFAULT;
		return -ENODEV;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static long isp_ccu_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			  unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case CCU_IOCTL_DEQUE_COMMAND: {
		int dummy = 0;

		if (copy_from_user(&dummy, uarg, sizeof(dummy)))
			return -EFAULT;
		return -ENODEV;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static struct mtk_shim_subsys isp_subsys = {
	.name = ISP_SUBSYS_NAME,
	.version = ISP_SUBSYS_VERSION,
};

static struct mtk_shim_dev isp_devs[] = {
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-isp",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_camera_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "kd_camera_hw",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_sensor_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "CAM_CAL_DRV",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_cam_cal_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera_eeprom",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_cam_cal_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "MAINAF",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_af_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-dip",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-dpe",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-fdvt",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_fdvt_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "ccu",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
		.ioctl = isp_ccu_ioctl,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-sysram",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
	},
	{
		.subsys = ISP_SUBSYS_NAME,
		.dev_name = "camera-pipemgr",
		.mode = 0660,
		.open = isp_dev_open,
		.release = isp_dev_release,
	},
};

static void isp_unregister_devs(size_t count)
{
	size_t i;

	for (i = count; i > 0; i--)
		mtk_shim_unregister_dev(&isp_devs[i - 1]);
}

static int __init mtk_shim_isp_init(void)
{
	size_t i;
	int ret;

	ret = mtk_shim_register_subsys(&isp_subsys);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(isp_devs); i++) {
		ret = mtk_shim_register_dev(&isp_devs[i]);
		if (ret) {
			isp_unregister_devs(i);
			mtk_shim_unregister_subsys(&isp_subsys);
			return ret;
		}
	}

	shim_info("isp v%s loaded (%zu nodes)\n",
		  ISP_SUBSYS_VERSION, ARRAY_SIZE(isp_devs));
	return 0;
}

static void __exit mtk_shim_isp_exit(void)
{
	isp_unregister_devs(ARRAY_SIZE(isp_devs));
	mtk_shim_unregister_subsys(&isp_subsys);
	shim_info("isp unloaded\n");
}

module_init(mtk_shim_isp_init);
module_exit(mtk_shim_isp_exit);

MODULE_DESCRIPTION("SM-A225F Camera/ISP/Sensor/AF/EEPROM ABI compat shim");
MODULE_LICENSE("GPL");
