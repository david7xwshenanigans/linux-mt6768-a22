/*
 * ION Compatibility Shim Driver
 *
 * Provides /dev/ion ioctl compatibility for legacy Android userspace
 * binaries (Gralloc, Camera HAL, HWComposer) backed by anonymous memory
 * and DMA-BUF export infrastructure.
 */
#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/xarray.h>

#define ION_IOC_MAGIC		'I'
#define ION_IOC_ALLOC		_IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data)
#define ION_IOC_FREE		_IOWR(ION_IOC_MAGIC, 1, struct ion_handle_data)
#define ION_IOC_MAP		_IOWR(ION_IOC_MAGIC, 2, struct ion_fd_data)
#define ION_IOC_SHARE		_IOWR(ION_IOC_MAGIC, 4, struct ion_fd_data)
#define ION_IOC_IMPORT		_IOWR(ION_IOC_MAGIC, 5, struct ion_fd_data)
#define ION_IOC_CUSTOM		_IOWR(ION_IOC_MAGIC, 6, struct ion_custom_data)

struct ion_allocation_data {
	size_t len;
	size_t align;
	unsigned int heap_id_mask;
	unsigned int flags;
	int handle;
};

struct ion_fd_data {
	int handle;
	int fd;
};

struct ion_handle_data {
	int handle;
};

struct ion_custom_data {
	unsigned int cmd;
	unsigned long arg;
};

struct compat_ion_allocation_data {
	compat_size_t len;
	compat_size_t align;
	unsigned int heap_id_mask;
	unsigned int flags;
	int handle;
};

#define COMPAT_ION_IOC_ALLOC	_IOWR(ION_IOC_MAGIC, 0, struct compat_ion_allocation_data)

struct ion_shim_client {
	struct xarray handles;
	struct mutex lock;
};

struct ion_shim_buf {
	struct file *shmem_filp;
	size_t size;
};

static struct sg_table *ion_shim_dmabuf_map(struct dma_buf_attachment *attach,
					    enum dma_data_direction dir)
{
	return ERR_PTR(-ENOTSUPP);
}

static void ion_shim_dmabuf_unmap(struct dma_buf_attachment *attach,
				  struct sg_table *sg,
				  enum dma_data_direction dir)
{
}

static void ion_shim_dmabuf_release(struct dma_buf *dmabuf)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	if (buf) {
		if (buf->shmem_filp)
			fput(buf->shmem_filp);
		kfree(buf);
	}
}

static int ion_shim_dmabuf_mmap(struct dma_buf *dmabuf, struct vm_area_struct *vma)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	if (!buf || !buf->shmem_filp)
		return -EINVAL;

	vma->vm_file = get_file(buf->shmem_filp);
	vma->vm_pgoff = 0;
	return buf->shmem_filp->f_op->mmap(buf->shmem_filp, vma);
}

static const struct dma_buf_ops ion_shim_dma_buf_ops = {
	.map_dma_buf	= ion_shim_dmabuf_map,
	.unmap_dma_buf	= ion_shim_dmabuf_unmap,
	.release	= ion_shim_dmabuf_release,
	.mmap		= ion_shim_dmabuf_mmap,
};

static struct dma_buf *ion_shim_alloc_dmabuf(size_t len)
{
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	struct ion_shim_buf *buf;
	struct dma_buf *dmabuf;

	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return ERR_PTR(-ENOMEM);

	buf->size = PAGE_ALIGN(len);
	buf->shmem_filp = shmem_file_setup("ion_shmem", buf->size, EMPTY_VMA_FLAGS);
	if (IS_ERR(buf->shmem_filp)) {
		int ret = PTR_ERR(buf->shmem_filp);

		kfree(buf);
		return ERR_PTR(ret);
	}

	exp_info.ops = &ion_shim_dma_buf_ops;
	exp_info.size = buf->size;
	exp_info.flags = O_RDWR;
	exp_info.priv = buf;

	dmabuf = dma_buf_export(&exp_info);
	if (IS_ERR(dmabuf)) {
		fput(buf->shmem_filp);
		kfree(buf);
		return dmabuf;
	}

	return dmabuf;
}

static int ion_shim_open(struct inode *inode, struct file *filp)
{
	struct ion_shim_client *client;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return -ENOMEM;

	xa_init_flags(&client->handles, XA_FLAGS_ALLOC1);
	mutex_init(&client->lock);
	filp->private_data = client;

	return nonseekable_open(inode, filp);
}

static int ion_shim_release(struct inode *inode, struct file *filp)
{
	struct ion_shim_client *client = filp->private_data;
	struct dma_buf *dmabuf;
	unsigned long index;

	if (!client)
		return 0;

	mutex_lock(&client->lock);
	xa_for_each(&client->handles, index, dmabuf) {
		dma_buf_put(dmabuf);
	}
	xa_destroy(&client->handles);
	mutex_unlock(&client->lock);
	mutex_destroy(&client->lock);
	kfree(client);

	return 0;
}

static long ion_shim_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct ion_shim_client *client = filp->private_data;
	int ret = 0;

	if (!client)
		return -EBADF;

	switch (cmd) {
	case ION_IOC_ALLOC: {
		struct ion_allocation_data data;
		struct dma_buf *dmabuf;
		u32 handle = 0;

		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;

		if (!data.len)
			return -EINVAL;

		dmabuf = ion_shim_alloc_dmabuf(data.len);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);

		mutex_lock(&client->lock);
		ret = xa_alloc(&client->handles, &handle, dmabuf,
			       xa_limit_32b, GFP_KERNEL);
		mutex_unlock(&client->lock);

		if (ret < 0) {
			dma_buf_put(dmabuf);
			return ret;
		}

		data.handle = (int)handle;
		if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
			mutex_lock(&client->lock);
			xa_erase(&client->handles, handle);
			mutex_unlock(&client->lock);
			dma_buf_put(dmabuf);
			return -EFAULT;
		}
		break;
	}

	case COMPAT_ION_IOC_ALLOC: {
		struct compat_ion_allocation_data cdata;
		struct dma_buf *dmabuf;
		u32 handle = 0;

		if (copy_from_user(&cdata, (void __user *)arg, sizeof(cdata)))
			return -EFAULT;

		if (!cdata.len)
			return -EINVAL;

		dmabuf = ion_shim_alloc_dmabuf(cdata.len);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);

		mutex_lock(&client->lock);
		ret = xa_alloc(&client->handles, &handle, dmabuf,
			       xa_limit_32b, GFP_KERNEL);
		mutex_unlock(&client->lock);

		if (ret < 0) {
			dma_buf_put(dmabuf);
			return ret;
		}

		cdata.handle = (int)handle;
		if (copy_to_user((void __user *)arg, &cdata, sizeof(cdata))) {
			mutex_lock(&client->lock);
			xa_erase(&client->handles, handle);
			mutex_unlock(&client->lock);
			dma_buf_put(dmabuf);
			return -EFAULT;
		}
		break;
	}

	case ION_IOC_FREE: {
		struct ion_handle_data data;
		struct dma_buf *dmabuf;

		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;

		mutex_lock(&client->lock);
		dmabuf = xa_erase(&client->handles, (unsigned long)data.handle);
		mutex_unlock(&client->lock);

		if (!dmabuf)
			return -EINVAL;

		dma_buf_put(dmabuf);
		break;
	}

	case ION_IOC_SHARE:
	case ION_IOC_MAP: {
		struct ion_fd_data data;
		struct dma_buf *dmabuf;
		int fd;

		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;

		mutex_lock(&client->lock);
		dmabuf = xa_load(&client->handles, (unsigned long)data.handle);
		if (dmabuf)
			get_dma_buf(dmabuf);
		mutex_unlock(&client->lock);

		if (!dmabuf)
			return -EINVAL;

		fd = dma_buf_fd(dmabuf, O_CLOEXEC);
		if (fd < 0) {
			dma_buf_put(dmabuf);
			return fd;
		}

		data.fd = fd;
		if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
			close_fd(fd);
			return -EFAULT;
		}
		break;
	}

	case ION_IOC_IMPORT: {
		struct ion_fd_data data;
		struct dma_buf *dmabuf;
		u32 handle = 0;

		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;

		dmabuf = dma_buf_get(data.fd);
		if (IS_ERR(dmabuf))
			return PTR_ERR(dmabuf);

		mutex_lock(&client->lock);
		ret = xa_alloc(&client->handles, &handle, dmabuf,
			       xa_limit_32b, GFP_KERNEL);
		mutex_unlock(&client->lock);

		if (ret < 0) {
			dma_buf_put(dmabuf);
			return ret;
		}

		data.handle = (int)handle;
		if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
			mutex_lock(&client->lock);
			xa_erase(&client->handles, handle);
			mutex_unlock(&client->lock);
			dma_buf_put(dmabuf);
			return -EFAULT;
		}
		break;
	}

	case ION_IOC_CUSTOM:
		/* Accept vendor multimedia cache maintenance calls */
		return 0;

	default:
		return -ENOTTY;
	}

	return 0;
}

static const struct file_operations ion_shim_fops = {
	.owner		= THIS_MODULE,
	.open		= ion_shim_open,
	.release	= ion_shim_release,
	.unlocked_ioctl	= ion_shim_ioctl,
	.compat_ioctl	= ion_shim_ioctl,
};

static struct miscdevice ion_shim_misc = {
	.minor		= MISC_DYNAMIC_MINOR,
	.name		= "ion",
	.fops		= &ion_shim_fops,
};

static int __init ion_shim_init(void)
{
	int ret;

	ret = misc_register(&ion_shim_misc);
	if (ret) {
		pr_err("ion_shim: failed to register /dev/ion (%d)\n", ret);
		return ret;
	}

	pr_info("ion_shim: /dev/ion compatibility interface registered\n");
	return 0;
}

static void __exit ion_shim_exit(void)
{
	misc_deregister(&ion_shim_misc);
}

module_init(ion_shim_init);
module_exit(ion_shim_exit);

MODULE_AUTHOR("Zears14");
MODULE_DESCRIPTION("Android ION Compatibility Shim");
MODULE_LICENSE("GPL v2");
