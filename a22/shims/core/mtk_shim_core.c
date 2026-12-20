// SPDX-License-Identifier: GPL-2.0-only
/*
 * mtk_shim_core: shared trap logger, /sys/kernel/mtk_shim introspection,
 * subsystem registry, miscdevice wrapper, optional dummy /dev traps, and
 * fake /sys write stubs for SM-A225F (MT6768) out-of-tree shims.
 */

#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/kobject.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#include "mtk_shim_core.h"

#define MTK_SHIM_MAX_TRAPS	256
#define MTK_SHIM_MAX_DUMMY_DEVS	16
#define MTK_SHIM_MAX_SYSFS_STUBS 32

static int trap_default_ret = -ENOTTY;
module_param(trap_default_ret, int, 0644);
MODULE_PARM_DESC(trap_default_ret,
		 "Return value for unhandled trapped ioctls (default -ENOTTY)");

static char *dummy_devs = "";
module_param(dummy_devs, charp, 0444);
MODULE_PARM_DESC(dummy_devs,
		 "Comma-separated dummy /dev/<name> trap nodes to register on load");

static char *stub_sysfs = "";
module_param(stub_sysfs, charp, 0444);
MODULE_PARM_DESC(stub_sysfs,
		 "Comma-separated stub knob names under /sys/kernel/mtk_shim/stubs/");

struct mtk_shim_trap_entry {
	enum mtk_shim_trap_kind kind;
	char subsys[MTK_SHIM_NAME_MAX];
	char target[MTK_SHIM_NAME_MAX];
	char last_comm[TASK_COMM_LEN];
	pid_t last_pid;
	unsigned int cmd;
	unsigned long last_arg;
	unsigned long count;
	bool used;
};

struct mtk_shim_sysfs_stub {
	struct kobj_attribute attr;
	char name[MTK_SHIM_NAME_MAX];
	char last_val[64];
	struct list_head node;
};

struct mtk_shim_dummy {
	struct mtk_shim_dev sdev;
	char name[MTK_SHIM_NAME_MAX];
};

static DEFINE_SPINLOCK(trap_lock);
static struct mtk_shim_trap_entry trap_table[MTK_SHIM_MAX_TRAPS];
static unsigned int trap_count;
static unsigned long trap_dropped;

static DEFINE_MUTEX(reg_lock);
static LIST_HEAD(subsys_list);
static LIST_HEAD(dev_list);
static LIST_HEAD(stub_list);

static struct kobject *shim_kobj;
static struct kobject *stubs_kobj;
static struct mtk_shim_dummy *dummy_entries[MTK_SHIM_MAX_DUMMY_DEVS];
static unsigned int dummy_count;

static const char *trap_kind_str(enum mtk_shim_trap_kind kind)
{
	switch (kind) {
	case MTK_SHIM_TRAP_OPEN:
		return "open";
	case MTK_SHIM_TRAP_IOCTL:
		return "ioctl";
	case MTK_SHIM_TRAP_READ:
		return "read";
	case MTK_SHIM_TRAP_WRITE:
		return "write";
	case MTK_SHIM_TRAP_MMAP:
		return "mmap";
	case MTK_SHIM_TRAP_SYSFS:
		return "sysfs";
	default:
		return "unk";
	}
}

int mtk_shim_trap_ret(void)
{
	return READ_ONCE(trap_default_ret);
}
EXPORT_SYMBOL_GPL(mtk_shim_trap_ret);

void mtk_shim_record_trap(enum mtk_shim_trap_kind kind, const char *subsys,
			  const char *target, unsigned int cmd,
			  unsigned long arg)
{
	const char *s = subsys ? subsys : "core";
	const char *t = target ? target : "-";
	unsigned long flags;
	unsigned int i;
	struct mtk_shim_trap_entry *e = NULL;
	bool is_new = false;

	spin_lock_irqsave(&trap_lock, flags);
	for (i = 0; i < trap_count; i++) {
		if (trap_table[i].used &&
		    trap_table[i].kind == kind &&
		    trap_table[i].cmd == cmd &&
		    strcmp(trap_table[i].subsys, s) == 0 &&
		    strcmp(trap_table[i].target, t) == 0) {
			e = &trap_table[i];
			break;
		}
	}
	if (!e) {
		if (trap_count < MTK_SHIM_MAX_TRAPS) {
			e = &trap_table[trap_count++];
			e->used = true;
			e->kind = kind;
			e->cmd = cmd;
			e->count = 0;
			strscpy(e->subsys, s, sizeof(e->subsys));
			strscpy(e->target, t, sizeof(e->target));
			is_new = true;
		} else {
			trap_dropped++;
		}
	}
	if (e) {
		e->count++;
		e->last_pid = current->pid;
		e->last_arg = arg;
		strscpy(e->last_comm, current->comm, sizeof(e->last_comm));
	}
	spin_unlock_irqrestore(&trap_lock, flags);

	if (is_new) {
		if (kind == MTK_SHIM_TRAP_IOCTL) {
			shim_trap("%s %s %s[%d] cmd=0x%08x dir=%u type=0x%02x nr=%u size=%u arg=0x%lx\n",
				  s, t, current->comm, current->pid, cmd,
				  _IOC_DIR(cmd), _IOC_TYPE(cmd),
				  _IOC_NR(cmd), _IOC_SIZE(cmd), arg);
		} else {
			shim_trap("%s %s %s %s[%d] arg=0x%lx\n",
				  trap_kind_str(kind), s, t,
				  current->comm, current->pid, arg);
		}
	}
}
EXPORT_SYMBOL_GPL(mtk_shim_record_trap);

long mtk_shim_trap_ioctl(const char *subsys, const char *dev_name,
			 unsigned int cmd, unsigned long arg)
{
	mtk_shim_record_trap(MTK_SHIM_TRAP_IOCTL, subsys, dev_name, cmd, arg);
	return mtk_shim_trap_ret();
}
EXPORT_SYMBOL_GPL(mtk_shim_trap_ioctl);

void mtk_shim_trap_open(const char *subsys, const char *dev_name)
{
	mtk_shim_record_trap(MTK_SHIM_TRAP_OPEN, subsys, dev_name, 0, 0);
}
EXPORT_SYMBOL_GPL(mtk_shim_trap_open);

static struct mtk_shim_dev *file_to_sdev(struct file *filp)
{
	struct miscdevice *mdev = filp->private_data;

	return container_of(mdev, struct mtk_shim_dev, miscdev);
}

static int shim_fops_open(struct inode *inode, struct file *filp)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);

	if (sdev->open)
		return sdev->open(sdev, filp);

	mtk_shim_trap_open(sdev->subsys, sdev->dev_name);
	return 0;
}

static int shim_fops_release(struct inode *inode, struct file *filp)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);

	if (sdev->release)
		return sdev->release(sdev, filp);
	return 0;
}

static ssize_t shim_fops_read(struct file *filp, char __user *buf,
			      size_t count, loff_t *ppos)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);

	if (sdev->read)
		return sdev->read(sdev, filp, buf, count, ppos);

	mtk_shim_record_trap(MTK_SHIM_TRAP_READ, sdev->subsys, sdev->dev_name,
			     0, (unsigned long)count);
	return 0;
}

static ssize_t shim_fops_write(struct file *filp, const char __user *buf,
			       size_t count, loff_t *ppos)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);

	if (sdev->write)
		return sdev->write(sdev, filp, buf, count, ppos);

	mtk_shim_record_trap(MTK_SHIM_TRAP_WRITE, sdev->subsys, sdev->dev_name,
			     0, (unsigned long)count);
	return count;
}

static int shim_fops_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);

	if (sdev->mmap)
		return sdev->mmap(sdev, filp, vma);

	mtk_shim_record_trap(MTK_SHIM_TRAP_MMAP, sdev->subsys, sdev->dev_name,
			     0, 0);
	return -ENODEV;
}

static long shim_fops_ioctl(struct file *filp, unsigned int cmd,
			    unsigned long arg)
{
	struct mtk_shim_dev *sdev = file_to_sdev(filp);
	long ret = -ENOIOCTLCMD;

	if (sdev->ioctl)
		ret = sdev->ioctl(sdev, filp, cmd, arg);

	if (ret == -ENOIOCTLCMD)
		return mtk_shim_trap_ioctl(sdev->subsys, sdev->dev_name, cmd, arg);

	return ret;
}

int mtk_shim_register_subsys(struct mtk_shim_subsys *sub)
{
	if (!sub || !sub->name)
		return -EINVAL;

	INIT_LIST_HEAD(&sub->node);
	mutex_lock(&reg_lock);
	list_add_tail(&sub->node, &subsys_list);
	mutex_unlock(&reg_lock);
	shim_info("registered subsys '%s' (%s)\n",
		  sub->name, sub->version ? sub->version : "0");
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_shim_register_subsys);

void mtk_shim_unregister_subsys(struct mtk_shim_subsys *sub)
{
	if (!sub)
		return;

	mutex_lock(&reg_lock);
	list_del_init(&sub->node);
	mutex_unlock(&reg_lock);
	shim_info("unregistered subsys '%s'\n", sub->name);
}
EXPORT_SYMBOL_GPL(mtk_shim_unregister_subsys);

int mtk_shim_register_dev(struct mtk_shim_dev *sdev)
{
	int ret;

	if (!sdev || !sdev->subsys || !sdev->dev_name)
		return -EINVAL;

	memset(&sdev->fops, 0, sizeof(sdev->fops));
	sdev->fops.owner = THIS_MODULE;
	sdev->fops.open = shim_fops_open;
	sdev->fops.release = shim_fops_release;
	sdev->fops.read = shim_fops_read;
	sdev->fops.write = shim_fops_write;
	sdev->fops.mmap = shim_fops_mmap;
	sdev->fops.unlocked_ioctl = shim_fops_ioctl;
	sdev->fops.compat_ioctl = shim_fops_ioctl;

	memset(&sdev->miscdev, 0, sizeof(sdev->miscdev));
	sdev->miscdev.minor = MISC_DYNAMIC_MINOR;
	sdev->miscdev.name = sdev->dev_name;
	sdev->miscdev.fops = &sdev->fops;
	sdev->miscdev.mode = sdev->mode ? sdev->mode : 0666;

	ret = misc_register(&sdev->miscdev);
	if (ret) {
		shim_err("failed to register /dev/%s (%s): %d\n",
			 sdev->dev_name, sdev->subsys, ret);
		return ret;
	}

	INIT_LIST_HEAD(&sdev->node);
	mutex_lock(&reg_lock);
	list_add_tail(&sdev->node, &dev_list);
	sdev->registered = true;
	mutex_unlock(&reg_lock);

	shim_info("registered /dev/%s (subsys=%s)\n",
		  sdev->dev_name, sdev->subsys);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_shim_register_dev);

void mtk_shim_unregister_dev(struct mtk_shim_dev *sdev)
{
	if (!sdev)
		return;

	mutex_lock(&reg_lock);
	if (!sdev->registered) {
		mutex_unlock(&reg_lock);
		return;
	}
	list_del_init(&sdev->node);
	sdev->registered = false;
	mutex_unlock(&reg_lock);

	misc_deregister(&sdev->miscdev);
	shim_info("unregistered /dev/%s (subsys=%s)\n",
		  sdev->dev_name, sdev->subsys);
}
EXPORT_SYMBOL_GPL(mtk_shim_unregister_dev);

static ssize_t sysfs_stub_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	struct mtk_shim_sysfs_stub *st =
		container_of(attr, struct mtk_shim_sysfs_stub, attr);

	return sysfs_emit(buf, "%s\n", st->last_val);
}

static ssize_t sysfs_stub_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	struct mtk_shim_sysfs_stub *st =
		container_of(attr, struct mtk_shim_sysfs_stub, attr);
	size_t n = min_t(size_t, count, sizeof(st->last_val) - 1);

	memcpy(st->last_val, buf, n);
	st->last_val[n] = '\0';
	strim(st->last_val);
	mtk_shim_record_trap(MTK_SHIM_TRAP_SYSFS, "stub", st->name, 0,
			     (unsigned long)count);
	return count;
}

int mtk_shim_add_sysfs_stub(const char *name)
{
	struct mtk_shim_sysfs_stub *st;
	int ret;

	if (!stubs_kobj || !name || !*name)
		return -EINVAL;

	mutex_lock(&reg_lock);
	if (list_count_nodes(&stub_list) >= MTK_SHIM_MAX_SYSFS_STUBS) {
		mutex_unlock(&reg_lock);
		return -ENOSPC;
	}
	mutex_unlock(&reg_lock);

	st = kzalloc(sizeof(*st), GFP_KERNEL);
	if (!st)
		return -ENOMEM;

	strscpy(st->name, name, sizeof(st->name));
	strscpy(st->last_val, "0", sizeof(st->last_val));
	sysfs_attr_init(&st->attr.attr);
	st->attr.attr.name = st->name;
	st->attr.attr.mode = 0644;
	st->attr.show = sysfs_stub_show;
	st->attr.store = sysfs_stub_store;

	ret = sysfs_create_file(stubs_kobj, &st->attr.attr);
	if (ret) {
		kfree(st);
		return ret;
	}

	INIT_LIST_HEAD(&st->node);
	mutex_lock(&reg_lock);
	list_add_tail(&st->node, &stub_list);
	mutex_unlock(&reg_lock);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_shim_add_sysfs_stub);

static ssize_t version_show(struct kobject *kobj, struct kobj_attribute *attr,
			    char *buf)
{
	return sysfs_emit(buf, "%d\n", MTK_SHIM_API_VERSION);
}
static struct kobj_attribute attr_version = __ATTR_RO(version);

static ssize_t subsystems_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	struct mtk_shim_subsys *sub;
	struct mtk_shim_dev *sdev;
	int len = 0;

	mutex_lock(&reg_lock);
	list_for_each_entry(sub, &subsys_list, node) {
		len += sysfs_emit_at(buf, len, "subsys %s %s\n",
				     sub->name,
				     sub->version ? sub->version : "0");
	}
	list_for_each_entry(sdev, &dev_list, node) {
		len += sysfs_emit_at(buf, len, "dev /dev/%s %s\n",
				     sdev->dev_name, sdev->subsys);
	}
	mutex_unlock(&reg_lock);
	return len;
}
static struct kobj_attribute attr_subsystems = __ATTR_RO(subsystems);

static ssize_t traps_show(struct kobject *kobj, struct kobj_attribute *attr,
			  char *buf)
{
	unsigned long flags;
	unsigned int i, n;
	unsigned long dropped;
	int len = 0;

	spin_lock_irqsave(&trap_lock, flags);
	n = trap_count;
	dropped = trap_dropped;
	for (i = 0; i < n && len < PAGE_SIZE - 160; i++) {
		const struct mtk_shim_trap_entry *e = &trap_table[i];

		if (!e->used)
			continue;
		len += sysfs_emit_at(buf, len,
				     "%s\t%s\t%s\t0x%08x\td=%u\tt=0x%02x\tnr=%u\tsz=%u\tn=%lu\t%s[%d]\n",
				     trap_kind_str(e->kind), e->subsys,
				     e->target, e->cmd,
				     _IOC_DIR(e->cmd), _IOC_TYPE(e->cmd),
				     _IOC_NR(e->cmd), _IOC_SIZE(e->cmd),
				     e->count, e->last_comm, e->last_pid);
	}
	spin_unlock_irqrestore(&trap_lock, flags);

	if (dropped)
		len += sysfs_emit_at(buf, len, "DROPPED\t%lu\n", dropped);
	return len;
}
static struct kobj_attribute attr_traps = __ATTR_RO(traps);

static ssize_t clear_store(struct kobject *kobj, struct kobj_attribute *attr,
			   const char *buf, size_t count)
{
	unsigned long flags;

	spin_lock_irqsave(&trap_lock, flags);
	memset(trap_table, 0, sizeof(trap_table));
	trap_count = 0;
	trap_dropped = 0;
	spin_unlock_irqrestore(&trap_lock, flags);
	return count;
}
static struct kobj_attribute attr_clear = __ATTR_WO(clear);

static struct attribute *core_attrs[] = {
	&attr_version.attr,
	&attr_subsystems.attr,
	&attr_traps.attr,
	&attr_clear.attr,
	NULL,
};

static const struct attribute_group core_attr_group = {
	.attrs = core_attrs,
};

static void register_param_dummies(void)
{
	char *dup, *cur, *tok;

	if (!dummy_devs || !*dummy_devs)
		return;

	dup = kstrdup(dummy_devs, GFP_KERNEL);
	if (!dup)
		return;

	cur = dup;
	while ((tok = strsep(&cur, ",")) != NULL &&
	       dummy_count < MTK_SHIM_MAX_DUMMY_DEVS) {
		struct mtk_shim_dummy *d;

		if (!*tok)
			continue;
		d = kzalloc(sizeof(*d), GFP_KERNEL);
		if (!d)
			break;
		strscpy(d->name, tok, sizeof(d->name));
		d->sdev.subsys = "dummy";
		d->sdev.dev_name = d->name;
		if (!mtk_shim_register_dev(&d->sdev))
			dummy_entries[dummy_count++] = d;
		else
			kfree(d);
	}
	kfree(dup);
}

static void register_param_stubs(void)
{
	char *dup, *cur, *tok;

	if (!stub_sysfs || !*stub_sysfs)
		return;

	dup = kstrdup(stub_sysfs, GFP_KERNEL);
	if (!dup)
		return;

	cur = dup;
	while ((tok = strsep(&cur, ",")) != NULL) {
		if (*tok)
			mtk_shim_add_sysfs_stub(tok);
	}
	kfree(dup);
}

static int __init mtk_shim_core_init(void)
{
	int ret;

	shim_kobj = kobject_create_and_add("mtk_shim", kernel_kobj);
	if (!shim_kobj)
		return -ENOMEM;

	ret = sysfs_create_group(shim_kobj, &core_attr_group);
	if (ret)
		goto err_kobj;

	stubs_kobj = kobject_create_and_add("stubs", shim_kobj);
	if (!stubs_kobj) {
		ret = -ENOMEM;
		goto err_group;
	}

	register_param_dummies();
	register_param_stubs();
	shim_info("core v%d loaded (trap_default_ret=%d, dummies=%u)\n",
		  MTK_SHIM_API_VERSION, trap_default_ret, dummy_count);
	return 0;

err_group:
	sysfs_remove_group(shim_kobj, &core_attr_group);
err_kobj:
	kobject_put(shim_kobj);
	shim_kobj = NULL;
	return ret;
}

static void __exit mtk_shim_core_exit(void)
{
	struct mtk_shim_sysfs_stub *st, *tmp;
	unsigned int i;

	for (i = 0; i < dummy_count; i++) {
		if (dummy_entries[i]) {
			mtk_shim_unregister_dev(&dummy_entries[i]->sdev);
			kfree(dummy_entries[i]);
			dummy_entries[i] = NULL;
		}
	}
	dummy_count = 0;

	mutex_lock(&reg_lock);
	list_for_each_entry_safe(st, tmp, &stub_list, node) {
		list_del_init(&st->node);
		sysfs_remove_file(stubs_kobj, &st->attr.attr);
		kfree(st);
	}
	mutex_unlock(&reg_lock);

	if (stubs_kobj) {
		kobject_put(stubs_kobj);
		stubs_kobj = NULL;
	}
	if (shim_kobj) {
		sysfs_remove_group(shim_kobj, &core_attr_group);
		kobject_put(shim_kobj);
		shim_kobj = NULL;
	}
	shim_info("core unloaded\n");
}

module_init(mtk_shim_core_init);
module_exit(mtk_shim_core_exit);

MODULE_DESCRIPTION("SM-A225F MTK ABI shim core (trap logger & registry)");
MODULE_LICENSE("GPL");
