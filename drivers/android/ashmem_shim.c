/*
 * Ashmem Compatibility Shim Driver
 *
 * Provides /dev/ashmem compatibility for legacy Android userspace
 * binaries (HALs, libutils, libcutils) backed by kernel shmem files.
 */

#include <linux/compat.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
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

#ifdef CONFIG_COMPAT
#define COMPAT_ASHMEM_SET_SIZE		_IOW(__ASHMEMIOC, 3, compat_size_t)
#define COMPAT_ASHMEM_SET_PROT_MASK	_IOW(__ASHMEMIOC, 5, unsigned int)
#endif

struct ashmem_shim_area {
	char name[ASHMEM_NAME_LEN];
	struct file *file;
	size_t size;
	unsigned long prot_mask;
	struct mutex lock;
};

static inline unsigned long calc_vm_may_flags(unsigned long prot)
{
	return _calc_vm_trans(prot, PROT_READ,  VM_MAYREAD) |
	       _calc_vm_trans(prot, PROT_WRITE, VM_MAYWRITE) |
	       _calc_vm_trans(prot, PROT_EXEC,  VM_MAYEXEC);
}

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
	unsigned long prot_mask;
	size_t req_len, req_off;
	int ret = 0;

	if (!asma)
		return -EBADF;

	mutex_lock(&asma->lock);
	if (!asma->size) {
		ret = -EINVAL;
		goto out;
	}

	req_len = vma->vm_end - vma->vm_start;
	req_off = vma->vm_pgoff << PAGE_SHIFT;
	if (req_off > asma->size || req_len > PAGE_ALIGN(asma->size) - req_off) {
		ret = -EINVAL;
		goto out;
	}

	prot_mask = asma->prot_mask;
	if ((vma->vm_flags & ~calc_vm_prot_bits(prot_mask, 0)) &
	    calc_vm_prot_bits(PROT_MASK, 0)) {
		ret = -EPERM;
		goto out;
	}
	vm_flags_clear(vma, calc_vm_may_flags(~prot_mask));

	if (!asma->file) {
		struct file *vmfile;

		vmfile = shmem_file_setup(asma->name, asma->size, EMPTY_VMA_FLAGS);
		if (IS_ERR(vmfile)) {
			ret = PTR_ERR(vmfile);
			goto out;
		}
		asma->file = vmfile;
	}

	ret = vfs_mmap(asma->file, vma);
	if (ret)
		goto out;

	vma_set_file(vma, asma->file);

out:
	mutex_unlock(&asma->lock);
	return ret;
}

static long ashmem_shim_set_prot_mask(struct ashmem_shim_area *asma,
				      unsigned long prot)
{
	long ret = 0;

	mutex_lock(&asma->lock);
	/* Only allow restricting permissions, never expanding */
	if ((asma->prot_mask & prot) != prot)
		ret = -EINVAL;
	else
		asma->prot_mask = prot;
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
		long len;

		len = strncpy_from_user(name, (const char __user *)arg,
					sizeof(name));
		if (len < 0)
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

	case ASHMEM_GET_NAME: {
		char name[ASHMEM_NAME_LEN];

		mutex_lock(&asma->lock);
		strscpy(name, asma->name, sizeof(name));
		mutex_unlock(&asma->lock);

		if (copy_to_user((void __user *)arg, name, sizeof(name)))
			ret = -EFAULT;
		break;
	}

	case ASHMEM_SET_SIZE:
#ifdef CONFIG_COMPAT
	case COMPAT_ASHMEM_SET_SIZE:
		if (cmd == COMPAT_ASHMEM_SET_SIZE)
			arg = (u32)arg;
#endif
		mutex_lock(&asma->lock);
		if (asma->file || !arg || arg > SIZE_MAX - PAGE_SIZE + 1)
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
#ifdef CONFIG_COMPAT
	case COMPAT_ASHMEM_SET_PROT_MASK:
		if (cmd == COMPAT_ASHMEM_SET_PROT_MASK)
			arg = (u32)arg;
#endif
		ret = ashmem_shim_set_prot_mask(asma, arg);
		break;

	case ASHMEM_GET_PROT_MASK:
		mutex_lock(&asma->lock);
		ret = asma->prot_mask;
		mutex_unlock(&asma->lock);
		break;

	case ASHMEM_PIN:
	case ASHMEM_UNPIN: {
		struct ashmem_pin pin;

		if (copy_from_user(&pin, (void __user *)arg, sizeof(pin)))
			return -EFAULT;

		mutex_lock(&asma->lock);
		if (!asma->file || !asma->size ||
		    !PAGE_ALIGNED(pin.offset) || !PAGE_ALIGNED(pin.len) ||
		    pin.offset > asma->size ||
		    (pin.len && pin.len > asma->size - pin.offset))
			ret = -EINVAL;
		else
			ret = ASHMEM_NOT_PURGED;
		mutex_unlock(&asma->lock);
		break;
	}

	case ASHMEM_GET_PIN_STATUS:
		return ASHMEM_IS_PINNED;

	case ASHMEM_PURGE_ALL_CACHES:
		if (!capable(CAP_SYS_ADMIN))
			return -EPERM;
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
