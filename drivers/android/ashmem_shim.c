/*
 * Ashmem Compatibility Shim Driver
 *
 * Provides /dev/ashmem compatibility for legacy Android userspace
 * binaries (HALs, libutils, libcutils) backed by kernel shmem files.
 */

#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/mman.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#define __ASHMEMIOC		0x77

#define ASHMEM_NAME_LEN		256
#define ASHMEM_NAME_DEF		"dev/ashmem"

#define ASHMEM_NOT_PURGED	0
#define ASHMEM_WAS_PURGED	1
#define ASHMEM_IS_UNPINNED	0
#define ASHMEM_IS_PINNED	1
#define PROT_MASK		(PROT_READ | PROT_WRITE | PROT_EXEC)

struct ashmem_pin {
	__u32 offset;
	__u32 len;
};

#define ASHMEM_SET_NAME		_IOW(__ASHMEMIOC, 1, char[ASHMEM_NAME_LEN])
#define ASHMEM_GET_NAME		_IOR(__ASHMEMIOC, 2, char[ASHMEM_NAME_LEN])
#define ASHMEM_SET_SIZE		_IOW(__ASHMEMIOC, 3, size_t)
#define ASHMEM_GET_SIZE		_IO(__ASHMEMIOC, 4)
#define ASHMEM_SET_PROT_MASK	_IOW(__ASHMEMIOC, 5, unsigned long)
#define ASHMEM_GET_PROT_MASK	_IO(__ASHMEMIOC, 6)
#define ASHMEM_PIN		_IOW(__ASHMEMIOC, 7, struct ashmem_pin)
#define ASHMEM_UNPIN		_IOW(__ASHMEMIOC, 8, struct ashmem_pin)
#define ASHMEM_GET_PIN_STATUS	_IO(__ASHMEMIOC, 9)
#define ASHMEM_PURGE_ALL_CACHES	_IO(__ASHMEMIOC, 10)

struct ashmem_shim_area {
	char name[ASHMEM_NAME_LEN];
	struct file *file;
	size_t size;
	unsigned long prot_mask;
	struct mutex lock;
};

static int ashmem_shim_open(struct inode *inode, struct file *filp)
{
	struct ashmem_shim_area *asma;

	asma = kzalloc(sizeof(*asma), GFP_KERNEL);
	if (!asma)
		return -ENOMEM;

	strscpy(asma->name, ASHMEM_NAME_DEF, sizeof(asma->name));
	asma->prot_mask = PROT_MASK;
	mutex_init(&asma->lock);
	filp->private_data = asma;

	return nonseekable_open(inode, filp);
}

static int ashmem_shim_release(struct inode *inode, struct file *filp)
{
	struct ashmem_shim_area *asma = filp->private_data;

	if (asma) {
		if (asma->file)
			fput(asma->file);
		mutex_destroy(&asma->lock);
		kfree(asma);
	}
	return 0;
}

static int ashmem_shim_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct ashmem_shim_area *asma = filp->private_data;
	int ret = 0;

	if (!asma)
		return -EBADF;

	mutex_lock(&asma->lock);
	if (!asma->size) {
		ret = -EINVAL;
		goto out;
	}

	if (!asma->file) {
		struct file *vmfile;

		vmfile = shmem_file_setup(asma->name, asma->size, EMPTY_VMA_FLAGS);
		if (IS_ERR(vmfile)) {
			ret = PTR_ERR(vmfile);
			goto out;
		}
		asma->file = vmfile;
	}

	vma->vm_file = get_file(asma->file);
	vma->vm_pgoff = 0;
	ret = asma->file->f_op->mmap(asma->file, vma);
	if (ret)
		fput(asma->file);

out:
	mutex_unlock(&asma->lock);
	return ret;
}

static long ashmem_shim_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct ashmem_shim_area *asma = filp->private_data;
	long ret = 0;

	if (!asma)
		return -EBADF;

	switch (cmd) {
	case ASHMEM_SET_NAME: {
		char name[ASHMEM_NAME_LEN];

		if (copy_from_user(name, (void __user *)arg, sizeof(name)))
			return -EFAULT;

		name[sizeof(name) - 1] = '\0';
		mutex_lock(&asma->lock);
		if (asma->file)
			ret = -EINVAL;
		else
			strscpy(asma->name, name, sizeof(asma->name));
		mutex_unlock(&asma->lock);
		break;
	}

	case ASHMEM_GET_NAME:
		mutex_lock(&asma->lock);
		if (copy_to_user((void __user *)arg, asma->name, sizeof(asma->name)))
			ret = -EFAULT;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_SET_SIZE:
		mutex_lock(&asma->lock);
		if (asma->file)
			ret = -EINVAL;
		else
			asma->size = (size_t)arg;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_GET_SIZE:
		mutex_lock(&asma->lock);
		ret = asma->size;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_SET_PROT_MASK:
		mutex_lock(&asma->lock);
		asma->prot_mask = arg;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_GET_PROT_MASK:
		mutex_lock(&asma->lock);
		ret = asma->prot_mask;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_PIN:
	case ASHMEM_UNPIN:
		/* Memory pinning stub; return success */
		return ASHMEM_NOT_PURGED;

	case ASHMEM_GET_PIN_STATUS:
		return ASHMEM_IS_PINNED;

	case ASHMEM_PURGE_ALL_CACHES:
		return 0;

	default:
		return -ENOTTY;
	}

	return ret;
}

static const struct file_operations ashmem_shim_fops = {
	.owner		= THIS_MODULE,
	.open		= ashmem_shim_open,
	.release	= ashmem_shim_release,
	.mmap		= ashmem_shim_mmap,
	.unlocked_ioctl	= ashmem_shim_ioctl,
	.compat_ioctl	= ashmem_shim_ioctl,
};

static struct miscdevice ashmem_shim_misc = {
	.minor		= MISC_DYNAMIC_MINOR,
	.name		= "ashmem",
	.fops		= &ashmem_shim_fops,
};

static int __init ashmem_shim_init(void)
{
	int ret;

	ret = misc_register(&ashmem_shim_misc);
	if (ret) {
		pr_err("ashmem_shim: failed to register /dev/ashmem (%d)\n", ret);
		return ret;
	}

	pr_info("ashmem_shim: /dev/ashmem compatibility interface registered\n");
	return 0;
}

static void __exit ashmem_shim_exit(void)
{
	misc_deregister(&ashmem_shim_misc);
}

module_init(ashmem_shim_init);
module_exit(ashmem_shim_exit);

MODULE_AUTHOR("Zears14");
MODULE_DESCRIPTION("Android Ashmem Compatibility Shim");
MODULE_LICENSE("GPL v2");
