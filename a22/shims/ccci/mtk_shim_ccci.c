// SPDX-License-Identifier: GPL-2.0-only
/*
 * mtk_shim_ccci: ABI compatibility shim for SM-A225F (MT6768) MD1 CCCI.
 *
 * Complements in-tree drivers/misc/mt6768_conn_md.c, which already exposes
 * read-only /sys/kernel/ccci/{boot,modem_info,md1_postfix,smc_status} from
 * LK's /chosen/ccci,modem_info_v2 and SMC status. This shim deliberately
 * does NOT touch /sys/kernel/ccci; any extra shim sysfs knobs go under
 * /sys/kernel/mtk_shim/stubs/ until full eccci is ported.
 *
 * Exposes safe offline MD1 control nodes and handles the verified CCCI_IOC_*
 * ('C' magic) query and boot-state ioctls from harness/slices/0x43.md so
 * ccci_mdinit/ccci_rpcd/libccci_util observe an honest offline modem state
 * instead of crashing or spinning. Unhandled commands (including _IO()
 * bringup requests and unrelated ALSA/camera/PDIC 'C' magic collisions)
 * return -ENOIOCTLCMD so mtk_shim_core logs and traps them.
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "mtk_shim_core.h"
#include "ccci_uapi_a22.h"

#define CCCI_SHIM_SUBSYS	"ccci"
#define CCCI_SHIM_VERSION	"0.1"
#define CCCI_SHIM_SYSFS_STUB	"ccci_md_state"

static bool enable_devs = true;
module_param(enable_devs, bool, 0444);
MODULE_PARM_DESC(enable_devs,
		 "Register stub /dev/ccci_* and /dev/ttyC0 nodes (default 1)");

/* Gate 1 ABI checks against stock-4.14 ccci_core.h and slice 0x43.md */
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_STATE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_INFO, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_EX_TYPE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_SIM_TYPE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_ENABLE_GET_SIM_TYPE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SET_MD_IMG_EXIST, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_IMG_EXIST, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_TYPE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_TYPE_SAVING, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_EXT_MD_POST_FIX, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_PROTOCOL_TYPE, char[16]);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SIM_LOCK_RANDOM_PATTERN, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SET_BOOT_DATA, unsigned int[16]);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SMEM_BASE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SMEM_TX_NOTIFY, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SMEM_RX_POLL, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SMEM_GET_STATE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_SET_MD_BOOT_MODE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MD_BOOT_MODE, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_CCB_CONFIG_LENGTH, unsigned int);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_CCB_CONFIG, struct ccci_ccb_config);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_CCB_CTRL_INFO, struct ccb_ctrl_info);
MTK_SHIM_ASSERT_IOCTL_SIZE(CCCI_IOC_GET_MDINIT_KILLED, unsigned int);

_Static_assert(CCCI_IOC_GET_MD_STATE == 0x80044301U, "GET_MD_STATE mismatch");
_Static_assert(CCCI_IOC_GET_MD_INFO == 0x80044308U, "GET_MD_INFO mismatch");
_Static_assert(CCCI_IOC_GET_MD_EX_TYPE == 0x80044309U, "GET_MD_EX_TYPE mismatch");
_Static_assert(CCCI_IOC_GET_SIM_TYPE == 0x8004431aU, "GET_SIM_TYPE mismatch");
_Static_assert(CCCI_IOC_ENABLE_GET_SIM_TYPE == 0x4004431bU, "ENABLE_GET_SIM_TYPE mismatch");
_Static_assert(CCCI_IOC_SET_MD_IMG_EXIST == 0x4004431dU, "SET_MD_IMG_EXIST mismatch");
_Static_assert(CCCI_IOC_GET_MD_IMG_EXIST == 0x8004431eU, "GET_MD_IMG_EXIST mismatch");
_Static_assert(CCCI_IOC_GET_MD_TYPE == 0x8004431fU, "GET_MD_TYPE mismatch");
_Static_assert(CCCI_IOC_GET_MD_TYPE_SAVING == 0x80044321U, "GET_MD_TYPE_SAVING mismatch");
_Static_assert(CCCI_IOC_GET_EXT_MD_POST_FIX == 0x80044322U, "GET_EXT_MD_POST_FIX mismatch");
_Static_assert(CCCI_IOC_GET_MD_PROTOCOL_TYPE == 0x8010432aU, "GET_MD_PROTOCOL_TYPE mismatch");
_Static_assert(CCCI_IOC_SIM_LOCK_RANDOM_PATTERN == 0x4004432eU, "SIM_LOCK_RANDOM_PATTERN mismatch");
_Static_assert(CCCI_IOC_SET_BOOT_DATA == 0x4040432fU, "SET_BOOT_DATA mismatch");
_Static_assert(CCCI_IOC_SMEM_BASE == 0x80044330U, "SMEM_BASE mismatch");
_Static_assert(CCCI_IOC_SMEM_TX_NOTIFY == 0x40044332U, "SMEM_TX_NOTIFY mismatch");
_Static_assert(CCCI_IOC_SMEM_RX_POLL == 0x80044333U, "SMEM_RX_POLL mismatch");
_Static_assert(CCCI_IOC_SMEM_GET_STATE == 0x80044335U, "SMEM_GET_STATE mismatch");
_Static_assert(CCCI_IOC_SET_MD_BOOT_MODE == 0x4004433aU, "SET_MD_BOOT_MODE mismatch");
_Static_assert(CCCI_IOC_GET_MD_BOOT_MODE == 0x8004433bU, "GET_MD_BOOT_MODE mismatch");
_Static_assert(CCCI_IOC_GET_CCB_CONFIG_LENGTH == 0x8004433fU, "GET_CCB_CONFIG_LENGTH mismatch");
_Static_assert(CCCI_IOC_GET_CCB_CONFIG == 0xc0184340U, "GET_CCB_CONFIG mismatch");
_Static_assert(CCCI_IOC_CCB_CTRL_INFO == 0xc0104347U, "CCB_CTRL_INFO mismatch");
_Static_assert(CCCI_IOC_GET_MDINIT_KILLED == 0x80044348U, "GET_MDINIT_KILLED mismatch");

struct ccci_shim_state {
	struct mutex lock;
	unsigned int sim_type_enable;
	unsigned int md_img_exist;
	unsigned int md_boot_mode;
	unsigned int boot_data[CCCI_BOOT_DATA_WORDS];
};

static struct ccci_shim_state ccci_state = {
	.lock = __MUTEX_INITIALIZER(ccci_state.lock),
};

static struct mtk_shim_subsys ccci_subsys = {
	.name = CCCI_SHIM_SUBSYS,
	.version = CCCI_SHIM_VERSION,
};

/*
 * Pin mtk_shim_ccci on open/release because mtk_shim_core sets
 * fops.owner = THIS_MODULE to core rather than the leaf shim module.
 */
static int ccci_shim_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;

	mtk_shim_trap_open(sdev->subsys, sdev->dev_name);
	return 0;
}

static int ccci_shim_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	module_put(THIS_MODULE);
	return 0;
}

static long ccci_put_u32(unsigned long arg, unsigned int val)
{
	if (put_user(val, (unsigned int __user *)arg))
		return -EFAULT;
	return 0;
}

static long ccci_get_u32(unsigned long arg, unsigned int *val)
{
	if (get_user(*val, (unsigned int __user *)arg))
		return -EFAULT;
	return 0;
}

static long ccci_shim_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			    unsigned int cmd, unsigned long arg)
{
	unsigned int val = 0;
	unsigned int boot_data[CCCI_BOOT_DATA_WORDS];
	char proto[CCCI_PROTOCOL_TYPE_LEN];
	struct ccci_ccb_config ccb_cfg;
	struct ccb_ctrl_info ctrl_info;
	long ret;

	switch (cmd) {
	case CCCI_IOC_GET_MD_STATE:
		return ccci_put_u32(arg, CCCI_MD_STATE_INVALID);

	case CCCI_IOC_GET_MD_INFO:
	case CCCI_IOC_GET_MD_EX_TYPE:
	case CCCI_IOC_GET_SIM_TYPE:
	case CCCI_IOC_GET_MD_TYPE:
	case CCCI_IOC_GET_MD_TYPE_SAVING:
	case CCCI_IOC_GET_EXT_MD_POST_FIX:
	case CCCI_IOC_SMEM_BASE:
	case CCCI_IOC_SMEM_GET_STATE:
	case CCCI_IOC_GET_CCB_CONFIG_LENGTH:
	case CCCI_IOC_GET_MDINIT_KILLED:
		return ccci_put_u32(arg, 0U);

	case CCCI_IOC_ENABLE_GET_SIM_TYPE:
		ret = ccci_get_u32(arg, &val);
		if (ret)
			return ret;
		mutex_lock(&ccci_state.lock);
		ccci_state.sim_type_enable = val;
		mutex_unlock(&ccci_state.lock);
		return 0;

	case CCCI_IOC_SET_MD_IMG_EXIST:
		ret = ccci_get_u32(arg, &val);
		if (ret)
			return ret;
		mutex_lock(&ccci_state.lock);
		ccci_state.md_img_exist = val;
		mutex_unlock(&ccci_state.lock);
		return 0;

	case CCCI_IOC_GET_MD_IMG_EXIST:
		mutex_lock(&ccci_state.lock);
		val = ccci_state.md_img_exist;
		mutex_unlock(&ccci_state.lock);
		return ccci_put_u32(arg, val);

	case CCCI_IOC_GET_MD_PROTOCOL_TYPE:
		memset(proto, 0, sizeof(proto));
		if (copy_to_user((void __user *)arg, proto, sizeof(proto)))
			return -EFAULT;
		return 0;

	case CCCI_IOC_SIM_LOCK_RANDOM_PATTERN:
		return ccci_get_u32(arg, &val);

	case CCCI_IOC_SET_BOOT_DATA:
		if (copy_from_user(boot_data, (const void __user *)arg,
				   sizeof(boot_data)))
			return -EFAULT;
		mutex_lock(&ccci_state.lock);
		memcpy(ccci_state.boot_data, boot_data, sizeof(boot_data));
		mutex_unlock(&ccci_state.lock);
		return 0;

	case CCCI_IOC_SMEM_TX_NOTIFY:
		ret = ccci_get_u32(arg, &val);
		if (ret)
			return ret;
		return -ENODEV;

	case CCCI_IOC_SMEM_RX_POLL:
		ret = ccci_put_u32(arg, 0U);
		if (ret)
			return ret;
		return -ENODEV;

	case CCCI_IOC_SET_MD_BOOT_MODE:
		ret = ccci_get_u32(arg, &val);
		if (ret)
			return ret;
		mutex_lock(&ccci_state.lock);
		ccci_state.md_boot_mode = val;
		mutex_unlock(&ccci_state.lock);
		return 0;

	case CCCI_IOC_GET_MD_BOOT_MODE:
		mutex_lock(&ccci_state.lock);
		val = ccci_state.md_boot_mode;
		mutex_unlock(&ccci_state.lock);
		return ccci_put_u32(arg, val);

	case CCCI_IOC_GET_CCB_CONFIG:
		if (copy_from_user(&ccb_cfg, (const void __user *)arg,
				   sizeof(ccb_cfg)))
			return -EFAULT;
		return -ENODEV;

	case CCCI_IOC_CCB_CTRL_INFO:
		if (copy_from_user(&ctrl_info, (const void __user *)arg,
				   sizeof(ctrl_info)))
			return -EFAULT;
		return -ENODEV;

	default:
		/*
		 * Fall through to mtk_shim_core trap logging for unhandled
		 * CCCI _IO() requests and ALSA/camera/PDIC 'C' collisions.
		 */
		return -ENOIOCTLCMD;
	}
}

#define CCCI_SHIM_DEV(_name) { \
	.subsys = CCCI_SHIM_SUBSYS, \
	.dev_name = _name, \
	.mode = 0660, \
	.open = ccci_shim_open, \
	.release = ccci_shim_release, \
	.ioctl = ccci_shim_ioctl, \
}

static struct mtk_shim_dev ccci_devs[] = {
	CCCI_SHIM_DEV("ccci_md1_sta"),
	CCCI_SHIM_DEV("ccci_ioctl0"),
	CCCI_SHIM_DEV("ccci_ioctl1"),
	CCCI_SHIM_DEV("ccci_rpc"),
	CCCI_SHIM_DEV("ccci_fs"),
	CCCI_SHIM_DEV("ccci_monitor"),
	CCCI_SHIM_DEV("ttyC0"),
};

static int __init mtk_shim_ccci_init(void)
{
	int i, ret;
	unsigned int registered = 0;

	ret = mtk_shim_register_subsys(&ccci_subsys);
	if (ret)
		return ret;

	/*
	 * mtk_shim_core owns stub lifetime until core unloads, so tolerate
	 * -EEXIST across rmmod/insmod cycles of mtk_shim_ccci.
	 */
	ret = mtk_shim_add_sysfs_stub(CCCI_SHIM_SYSFS_STUB);
	if (ret && ret != -EEXIST)
		shim_warn("ccci: failed to add sysfs stub %s: %d\n",
			  CCCI_SHIM_SYSFS_STUB, ret);

	if (enable_devs) {
		for (i = 0; i < (int)ARRAY_SIZE(ccci_devs); i++) {
			ret = mtk_shim_register_dev(&ccci_devs[i]);
			if (ret)
				goto err_unreg;
			registered++;
		}
	}

	shim_info("ccci v%s loaded (devs=%u, offline stub complementing mt6768_conn_md)\n",
		  CCCI_SHIM_VERSION, registered);
	return 0;

err_unreg:
	while (--i >= 0)
		mtk_shim_unregister_dev(&ccci_devs[i]);
	mtk_shim_unregister_subsys(&ccci_subsys);
	return ret;
}

static void __exit mtk_shim_ccci_exit(void)
{
	int i;

	for (i = (int)ARRAY_SIZE(ccci_devs) - 1; i >= 0; i--)
		mtk_shim_unregister_dev(&ccci_devs[i]);
	mtk_shim_unregister_subsys(&ccci_subsys);
	shim_info("ccci unloaded\n");
}

module_init(mtk_shim_ccci_init);
module_exit(mtk_shim_ccci_exit);

MODULE_DESCRIPTION("SM-A225F MTK CCCI offline ABI compatibility shim");
MODULE_LICENSE("GPL");
