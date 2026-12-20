/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Shared ABI compatibility core API for SM-A225F (MT6768) out-of-tree shims.
 *
 * Every subsystem shim (ashmem, ion, ged, disp, ccci, sec, isp) links against
 * mtk_shim_core.ko for rate-limited trap logging, /sys/kernel/mtk_shim
 * introspection, miscdevice boilerplate, and compile-time ioctl size checks.
 */

#ifndef MTK_SHIM_CORE_H
#define MTK_SHIM_CORE_H

#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/printk.h>
#include <linux/types.h>

#define MTK_SHIM_API_VERSION	1
#define MTK_SHIM_PFX		"mtk_shim: "
#define MTK_SHIM_NAME_MAX	32

#define shim_info(fmt, ...)	pr_info(MTK_SHIM_PFX fmt, ##__VA_ARGS__)
#define shim_warn(fmt, ...)	pr_warn(MTK_SHIM_PFX fmt, ##__VA_ARGS__)
#define shim_err(fmt, ...)	pr_err(MTK_SHIM_PFX fmt, ##__VA_ARGS__)
#define shim_trap(fmt, ...)	pr_warn_ratelimited(MTK_SHIM_PFX "TRAP " fmt, ##__VA_ARGS__)

/*
 * Gate 1 ABI check: enforce that every implemented ioctl command encodes the
 * exact struct size expected by stock-4.14 userspace binaries.
 */
#define MTK_SHIM_ASSERT_IOCTL_SIZE(cmd, st) \
	_Static_assert(_IOC_SIZE(cmd) == sizeof(st), \
		       "ioctl ABI size mismatch for " #cmd)

enum mtk_shim_trap_kind {
	MTK_SHIM_TRAP_OPEN = 0,
	MTK_SHIM_TRAP_IOCTL,
	MTK_SHIM_TRAP_READ,
	MTK_SHIM_TRAP_WRITE,
	MTK_SHIM_TRAP_MMAP,
	MTK_SHIM_TRAP_SYSFS,
};

struct mtk_shim_subsys {
	const char *name;
	const char *version;
	struct list_head node;
};

struct mtk_shim_dev {
	const char *subsys;
	const char *dev_name;
	umode_t mode;
	void *priv;

	int (*open)(struct mtk_shim_dev *sdev, struct file *filp);
	int (*release)(struct mtk_shim_dev *sdev, struct file *filp);
	ssize_t (*read)(struct mtk_shim_dev *sdev, struct file *filp,
			char __user *buf, size_t count, loff_t *ppos);
	ssize_t (*write)(struct mtk_shim_dev *sdev, struct file *filp,
			 const char __user *buf, size_t count, loff_t *ppos);
	int (*mmap)(struct mtk_shim_dev *sdev, struct file *filp,
		    struct vm_area_struct *vma);
	/*
	 * Return -ENOIOCTLCMD to fall through to core trap logging +
	 * trap_default_ret. Otherwise return value is passed straight to
	 * userspace.
	 */
	long (*ioctl)(struct mtk_shim_dev *sdev, struct file *filp,
		      unsigned int cmd, unsigned long arg);

	/* Internal state managed by mtk_shim_core */
	struct miscdevice miscdev;
	struct file_operations fops;
	struct list_head node;
	bool registered;
};

int mtk_shim_trap_ret(void);
void mtk_shim_record_trap(enum mtk_shim_trap_kind kind, const char *subsys,
			  const char *target, unsigned int cmd,
			  unsigned long arg);
long mtk_shim_trap_ioctl(const char *subsys, const char *dev_name,
			 unsigned int cmd, unsigned long arg);
void mtk_shim_trap_open(const char *subsys, const char *dev_name);

int mtk_shim_register_subsys(struct mtk_shim_subsys *sub);
void mtk_shim_unregister_subsys(struct mtk_shim_subsys *sub);

int mtk_shim_register_dev(struct mtk_shim_dev *sdev);
void mtk_shim_unregister_dev(struct mtk_shim_dev *sdev);

int mtk_shim_add_sysfs_stub(const char *name);

#endif /* MTK_SHIM_CORE_H */
