// SPDX-License-Identifier: GPL-2.0-only
/*
 * mtk_shim_sec: stubbed trap devices and sysfs placeholders for SM-A225F
 * Samsung/TEEGRIS/TZIC/MobiCore ABI compatibility.
 *
 * Registers trap-only miscdevices via mtk_shim_register_dev() for nodes
 * referenced by stock userspace/SELinux policy that are NOT already provided
 * by in-tree drivers (deliberately avoids /dev/goodix_fp from goodix_fp_a22.c,
 * /dev/pn547 from pn547_a22.c, and optional alternate sensor /dev/esfp0).
 *
 * Default-enabled stub set (enable_stubs=1) covers the active TEEGRIS v4 and
 * TZIC stack (vendor/etc/init/teegris_v4.rc, vendor/bin/tzdaemon,
 * system/system/lib64/libterrier.so):
 *   /dev/tzdev, /dev/tziwsock, /dev/tziwshmem, /dev/tzirs, /dev/tzic
 *
 * Opt-in MobiCore/Kinibi set (enable_mobicore=1) covers SELinux-referenced
 * nodes from stock-4.14 drivers/misc/mediatek/gud:
 *   /dev/mobicore, /dev/mobicore-user, /dev/t-base-tui
 *
 * All ioctls fall through to mtk_shim_core trap logging and return
 * mtk_shim_trap_ret() (default -ENOTTY). Stock-4.14 UAPI structs and command
 * sizes are verified at compile time via MTK_SHIM_ASSERT_IOCTL_SIZE().
 */

#include <linux/errno.h>
#include <linux/ioctl.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/types.h>

#include "mtk_shim_core.h"

#define SEC_SUBSYS_NAME		"sec"
#define SEC_SUBSYS_VERSION	"0.1"

/* Stock-4.14 TEEGRIS v4 (drivers/misc/tzdev/4.2.1/tz_common.h) */
#define TZ_IOC_MAGIC			'c'
#define SYSCONF_SWD_VERSION_LEN		256
#define CPU_CLUSTER_MAX			3

struct sysconf_cluster_info {
	__u32 type;
	__u32 nr_cpus;
	__u32 mask;
} __packed;

struct tzio_swd_sysconf {
	__u32 os_version;
	__u32 cpu_num;
	__u32 flags;
	__u32 nr_clusters;
	struct sysconf_cluster_info cluster_info[CPU_CLUSTER_MAX];
	char version[SYSCONF_SWD_VERSION_LEN];
} __packed;

struct tzio_nwd_sysconf {
	__u32 iwi_event;
	__u32 iwi_panic;
	__u32 flags;
} __packed;

struct tzio_sysconf {
	struct tzio_nwd_sysconf nwd_sysconf;
	struct tzio_swd_sysconf swd_sysconf;
} __packed;

struct tzio_mem_register {
	__u64 size;
	__u32 write;
} __packed;

#define TZIO_MEM_REGISTER		_IOW(TZ_IOC_MAGIC, 120, struct tzio_mem_register)
#define TZIO_CRYPTO_CLOCK_CONTROL	_IOW(TZ_IOC_MAGIC, 123, int)
#define TZIO_GET_SYSCONF		_IOW(TZ_IOC_MAGIC, 124, struct tzio_sysconf)
#define TZIO_BOOST_ON			_IOW(TZ_IOC_MAGIC, 125, int)
#define TZIO_BOOST_OFF			_IOW(TZ_IOC_MAGIC, 126, int)
#define TZIO_UIWSOCK_CONNECT		_IOW(TZ_IOC_MAGIC, 130, int)
#define TZIO_UIWSOCK_WAIT_CONNECTION	_IOW(TZ_IOC_MAGIC, 131, int)
#define TZIO_UIWSOCK_SEND		_IOW(TZ_IOC_MAGIC, 132, int)
#define TZIO_UIWSOCK_RECV_MSG		_IOWR(TZ_IOC_MAGIC, 133, int)
#define TZIO_UIWSOCK_LISTEN		_IOWR(TZ_IOC_MAGIC, 134, int)
#define TZIO_UIWSOCK_ACCEPT		_IOWR(TZ_IOC_MAGIC, 135, int)
#define TZIO_UIWSOCK_GETSOCKOPT		_IOWR(TZ_IOC_MAGIC, 136, int)
#define TZIO_UIWSOCK_SETSOCKOPT		_IOWR(TZ_IOC_MAGIC, 137, int)

/* Stock-4.14 TEEGRIS v4 IRS (drivers/misc/tzdev/4.2.1/extensions/irs.h) */
#define TZIRS_IOC_MAGIC			'h'

struct irs_ctx {
	__u32 id;
	__u32 func_cmd;
	__u32 value;
};

#define IOCTL_IRS_CMD			_IOWR(TZIRS_IOC_MAGIC, 1, struct irs_ctx)

/* Stock-4.14 Samsung TZIC (drivers/security/samsung/tzic/tzic64.c) */
#define TZIC_IOC_MAGIC			0x9e
#define TZIC_IOCTL_GET_FUSE_REQ		_IO(TZIC_IOC_MAGIC, 0)
#define TZIC_IOCTL_SET_FUSE_REQ		_IO(TZIC_IOC_MAGIC, 1)
#define TZIC_IOCTL_SET_FUSE_REQ_DEFAULT	_IO(TZIC_IOC_MAGIC, 2)
#define TZIC_IOCTL_GET_FUSE_REQ_NEW	_IO(TZIC_IOC_MAGIC, 10)
#define TZIC_IOCTL_SET_FUSE_REQ_NEW	_IO(TZIC_IOC_MAGIC, 11)

MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_MEM_REGISTER, struct tzio_mem_register);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_GET_SYSCONF, struct tzio_sysconf);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_CRYPTO_CLOCK_CONTROL, int);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_BOOST_ON, int);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_BOOST_OFF, int);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_UIWSOCK_CONNECT, int);
MTK_SHIM_ASSERT_IOCTL_SIZE(TZIO_UIWSOCK_RECV_MSG, int);
MTK_SHIM_ASSERT_IOCTL_SIZE(IOCTL_IRS_CMD, struct irs_ctx);
_Static_assert(TZIO_MEM_REGISTER == 0x400c6378U,
	       "TZIO_MEM_REGISTER must match stock tzdaemon");
_Static_assert(TZIO_GET_SYSCONF == 0x4140637cU,
	       "TZIO_GET_SYSCONF must match stock tzdaemon");
_Static_assert(IOCTL_IRS_CMD == 0xc00c6801U,
	       "IOCTL_IRS_CMD must match stock libterrier.so");
_Static_assert(TZIC_IOCTL_GET_FUSE_REQ == 0x00009e00U,
	       "TZIC_IOCTL_GET_FUSE_REQ must match stock libterrier.so");

static bool enable_stubs = true;
module_param(enable_stubs, bool, 0444);
MODULE_PARM_DESC(enable_stubs,
		 "Register TEEGRIS v4 / TZIC trap nodes and sysfs stubs (default 1)");

static bool enable_mobicore;
module_param(enable_mobicore, bool, 0444);
MODULE_PARM_DESC(enable_mobicore,
		 "Register optional MobiCore/t-base trap nodes (default 0)");

static struct mtk_shim_subsys sec_subsys = {
	.name = SEC_SUBSYS_NAME,
	.version = SEC_SUBSYS_VERSION,
};

static struct mtk_shim_dev sec_stub_devs[] = {
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "tzdev",
		.mode = 0660,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "tziwsock",
		.mode = 0660,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "tziwshmem",
		.mode = 0660,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "tzirs",
		.mode = 0660,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "tzic",
		.mode = 0660,
	},
};

static struct mtk_shim_dev sec_mobicore_devs[] = {
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "mobicore",
		.mode = 0660,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "mobicore-user",
		.mode = 0666,
	},
	{
		.subsys = SEC_SUBSYS_NAME,
		.dev_name = "t-base-tui",
		.mode = 0660,
	},
};

static const char * const sec_sysfs_stubs[] = {
	"sec_iccc_ready",
	"sec_tz_status",
	"sec_knox_warranty",
};

static void sec_unregister_array(struct mtk_shim_dev *devs, size_t count)
{
	size_t i;

	for (i = count; i > 0; i--)
		mtk_shim_unregister_dev(&devs[i - 1]);
}

static int sec_register_array(struct mtk_shim_dev *devs, size_t count)
{
	size_t i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = mtk_shim_register_dev(&devs[i]);
		if (ret) {
			sec_unregister_array(devs, i);
			return ret;
		}
	}
	return 0;
}

static void sec_register_sysfs_stubs(void)
{
	size_t i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(sec_sysfs_stubs); i++) {
		ret = mtk_shim_add_sysfs_stub(sec_sysfs_stubs[i]);
		if (ret && ret != -EEXIST)
			shim_warn("sec: sysfs stub '%s' failed: %d\n",
				  sec_sysfs_stubs[i], ret);
	}
}

static int __init mtk_shim_sec_init(void)
{
	int ret;

	ret = mtk_shim_register_subsys(&sec_subsys);
	if (ret)
		return ret;

	if (enable_stubs) {
		ret = sec_register_array(sec_stub_devs,
					 ARRAY_SIZE(sec_stub_devs));
		if (ret)
			goto err_subsys;
	}

	if (enable_mobicore) {
		ret = sec_register_array(sec_mobicore_devs,
					 ARRAY_SIZE(sec_mobicore_devs));
		if (ret)
			goto err_stubs;
	}

	if (enable_stubs)
		sec_register_sysfs_stubs();

	shim_info("sec v%s loaded (enable_stubs=%d, enable_mobicore=%d)\n",
		  SEC_SUBSYS_VERSION, enable_stubs, enable_mobicore);
	return 0;

err_stubs:
	if (enable_stubs)
		sec_unregister_array(sec_stub_devs, ARRAY_SIZE(sec_stub_devs));
err_subsys:
	mtk_shim_unregister_subsys(&sec_subsys);
	return ret;
}

static void __exit mtk_shim_sec_exit(void)
{
	sec_unregister_array(sec_mobicore_devs, ARRAY_SIZE(sec_mobicore_devs));
	sec_unregister_array(sec_stub_devs, ARRAY_SIZE(sec_stub_devs));
	mtk_shim_unregister_subsys(&sec_subsys);
	shim_info("sec unloaded\n");
}

module_init(mtk_shim_sec_init);
module_exit(mtk_shim_sec_exit);

MODULE_DESCRIPTION("SM-A225F Samsung/TEE/TZIC ABI trap shim");
MODULE_LICENSE("GPL");
