/*
 * ION Compatibility Shim Driver
 *
 * Provides /dev/ion ioctl compatibility for legacy Android userspace
 * binaries (Gralloc, Camera HAL, HWComposer) backed by shmem pages
 * and full DMA-BUF export/mapping infrastructure.
 */
#include <linux/compat.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioctl.h>
#include <linux/iosys-map.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pagemap.h>
#include <linux/scatterlist.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/xarray.h>

#define ION_IOC_MAGIC		'I'
#define ION_IOC_ALLOC		_IOWR(ION_IOC_MAGIC, 0, struct ion_allocation_data)
#define ION_IOC_FREE		_IOWR(ION_IOC_MAGIC, 1, struct ion_handle_data)
#define ION_IOC_MAP		_IOWR(ION_IOC_MAGIC, 2, struct ion_fd_data)
#define ION_IOC_SHARE		_IOWR(ION_IOC_MAGIC, 4, struct ion_fd_data)
#define ION_IOC_IMPORT		_IOWR(ION_IOC_MAGIC, 5, struct ion_fd_data)
#define ION_IOC_CUSTOM		_IOWR(ION_IOC_MAGIC, 6, struct ion_custom_data)
#define ION_IOC_SYNC		_IOWR(ION_IOC_MAGIC, 7, struct ion_fd_data)
#define ION_IOC_HEAP_QUERY	_IOWR(ION_IOC_MAGIC, 8, struct ion_heap_query)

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

struct ion_heap_data {
	char name[32];
	__u32 type;
	__u32 heap_id;
	__u32 reserved0;
	__u32 reserved1;
	__u32 reserved2;
};

struct ion_heap_query {
	__u32 cnt;
	__u32 reserved0;
	__u64 heaps;
	__u32 reserved1;
	__u32 reserved2;
};

#ifdef CONFIG_COMPAT
struct compat_ion_allocation_data {
	compat_size_t len;
	compat_size_t align;
	unsigned int heap_id_mask;
	unsigned int flags;
	int handle;
};

struct compat_ion_custom_data {
	compat_uint_t cmd;
	compat_ulong_t arg;
};

#define COMPAT_ION_IOC_ALLOC	_IOWR(ION_IOC_MAGIC, 0, struct compat_ion_allocation_data)
#define COMPAT_ION_IOC_CUSTOM	_IOWR(ION_IOC_MAGIC, 6, struct compat_ion_custom_data)
#endif

struct ion_shim_client {
	struct xarray handles;
	struct mutex lock;
};

struct ion_shim_buf {
	struct file *shmem_filp;
	size_t size;
	unsigned long nr_pages;
	struct page **pages;
	struct mutex lock;
	unsigned int pin_cnt;
};

static int ion_shim_pin_pages_locked(struct ion_shim_buf *buf)
{
	struct address_space *mapping = buf->shmem_filp->f_mapping;
	unsigned long i;

	if (buf->pin_cnt > 0) {
		buf->pin_cnt++;
		return 0;
	}

	buf->pages = kvmalloc_array(buf->nr_pages, sizeof(*buf->pages), GFP_KERNEL);
	if (!buf->pages)
		return -ENOMEM;

	for (i = 0; i < buf->nr_pages; i++) {
		struct page *page = shmem_read_mapping_page(mapping, i);

		if (IS_ERR(page)) {
			while (i--)
				put_page(buf->pages[i]);
			kvfree(buf->pages);
			buf->pages = NULL;
			return PTR_ERR(page);
		}
		buf->pages[i] = page;
	}

	buf->pin_cnt = 1;
	return 0;
}

static void ion_shim_unpin_pages_locked(struct ion_shim_buf *buf)
{
	unsigned long i;

	if (!buf->pin_cnt)
		return;

	buf->pin_cnt--;
	if (buf->pin_cnt > 0)
		return;

	if (buf->pages) {
		for (i = 0; i < buf->nr_pages; i++)
			put_page(buf->pages[i]);
		kvfree(buf->pages);
		buf->pages = NULL;
	}
}

static struct sg_table *ion_shim_dmabuf_map(struct dma_buf_attachment *attach,
					    enum dma_data_direction dir)
{
	struct ion_shim_buf *buf = attach->dmabuf->priv;
	struct sg_table *sgt;
	int ret;

	if (!buf || !buf->shmem_filp)
		return ERR_PTR(-EINVAL);

	mutex_lock(&buf->lock);
	ret = ion_shim_pin_pages_locked(buf);
	if (ret) {
		mutex_unlock(&buf->lock);
		return ERR_PTR(ret);
	}

	sgt = kzalloc(sizeof(*sgt), GFP_KERNEL);
	if (!sgt) {
		ret = -ENOMEM;
		goto err_unpin;
	}

	ret = sg_alloc_table_from_pages(sgt, buf->pages, buf->nr_pages,
					0, buf->size, GFP_KERNEL);
	if (ret)
		goto err_free_sgt;

	ret = dma_map_sgtable(attach->dev, sgt, dir, 0);
	if (ret)
		goto err_free_table;

	mutex_unlock(&buf->lock);
	return sgt;

err_free_table:
	sg_free_table(sgt);
err_free_sgt:
	kfree(sgt);
err_unpin:
	ion_shim_unpin_pages_locked(buf);
	mutex_unlock(&buf->lock);
	return ERR_PTR(ret);
}

static void ion_shim_dmabuf_unmap(struct dma_buf_attachment *attach,
				  struct sg_table *sgt,
				  enum dma_data_direction dir)
{
	struct ion_shim_buf *buf = attach->dmabuf->priv;

	if (!sgt)
		return;

	dma_unmap_sgtable(attach->dev, sgt, dir, 0);
	sg_free_table(sgt);
	kfree(sgt);

	if (buf) {
		mutex_lock(&buf->lock);
		ion_shim_unpin_pages_locked(buf);
		mutex_unlock(&buf->lock);
	}
}

static int ion_shim_dmabuf_vmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	void *vaddr;
	int ret;

	mutex_lock(&buf->lock);
	ret = ion_shim_pin_pages_locked(buf);
	if (ret) {
		mutex_unlock(&buf->lock);
		return ret;
	}

	vaddr = vmap(buf->pages, buf->nr_pages, VM_MAP, PAGE_KERNEL);
	if (!vaddr) {
		ion_shim_unpin_pages_locked(buf);
		mutex_unlock(&buf->lock);
		return -ENOMEM;
	}
	mutex_unlock(&buf->lock);

	iosys_map_set_vaddr(map, vaddr);
	return 0;
}

static void ion_shim_dmabuf_vunmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	if (!iosys_map_is_null(map)) {
		vunmap(map->vaddr);
		iosys_map_clear(map);
	}

	if (buf) {
		mutex_lock(&buf->lock);
		ion_shim_unpin_pages_locked(buf);
		mutex_unlock(&buf->lock);
	}
}

static int ion_shim_dmabuf_begin_cpu_access(struct dma_buf *dmabuf,
					    enum dma_data_direction dir)
{
	return 0;
}

static int ion_shim_dmabuf_end_cpu_access(struct dma_buf *dmabuf,
					  enum dma_data_direction dir)
{
	return 0;
}

static void ion_shim_dmabuf_release(struct dma_buf *dmabuf)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	if (buf) {
		mutex_lock(&buf->lock);
		if (buf->pin_cnt) {
			buf->pin_cnt = 1;
			ion_shim_unpin_pages_locked(buf);
		}
		mutex_unlock(&buf->lock);
		if (buf->shmem_filp)
			fput(buf->shmem_filp);
		mutex_destroy(&buf->lock);
		kfree(buf);
	}
}

static int ion_shim_dmabuf_mmap(struct dma_buf *dmabuf, struct vm_area_struct *vma)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	int ret;

	if (!buf || !buf->shmem_filp)
		return -EINVAL;

	ret = vfs_mmap(buf->shmem_filp, vma);
	if (ret)
		return ret;

	vma_set_file(vma, buf->shmem_filp);
	return 0;
}

static const struct dma_buf_ops ion_shim_dma_buf_ops = {
	.map_dma_buf		= ion_shim_dmabuf_map,
	.unmap_dma_buf		= ion_shim_dmabuf_unmap,
	.release		= ion_shim_dmabuf_release,
	.mmap			= ion_shim_dmabuf_mmap,
	.vmap			= ion_shim_dmabuf_vmap,
	.vunmap			= ion_shim_dmabuf_vunmap,
	.begin_cpu_access	= ion_shim_dmabuf_begin_cpu_access,
	.end_cpu_access		= ion_shim_dmabuf_end_cpu_access,
};

static struct dma_buf *ion_shim_alloc_dmabuf(size_t len)
{
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	struct ion_shim_buf *buf;
	struct dma_buf *dmabuf;

	if (!len || len > SIZE_MAX - PAGE_SIZE + 1)
		return ERR_PTR(-EINVAL);

	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return ERR_PTR(-ENOMEM);

	mutex_init(&buf->lock);
	buf->size = PAGE_ALIGN(len);
	buf->nr_pages = buf->size >> PAGE_SHIFT;
	buf->shmem_filp = shmem_file_setup("ion_shmem", buf->size, EMPTY_VMA_FLAGS);
	if (IS_ERR(buf->shmem_filp)) {
		int ret = PTR_ERR(buf->shmem_filp);

		mutex_destroy(&buf->lock);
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
		mutex_destroy(&buf->lock);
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

#ifdef CONFIG_COMPAT
	case COMPAT_ION_IOC_ALLOC: {
		struct compat_ion_allocation_data cdata;
		struct dma_buf *dmabuf;
		u32 handle = 0;

		if (copy_from_user(&cdata, (void __user *)arg, sizeof(cdata)))
			return -EFAULT;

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
#endif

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

		fd = get_unused_fd_flags(O_CLOEXEC);
		if (fd < 0) {
			dma_buf_put(dmabuf);
			return fd;
		}

		data.fd = fd;
		if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
			put_unused_fd(fd);
			dma_buf_put(dmabuf);
			return -EFAULT;
		}

		fd_install(fd, dmabuf->file);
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

	case ION_IOC_SYNC: {
		struct ion_fd_data data;

		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;
		return 0;
	}

	case ION_IOC_HEAP_QUERY: {
		struct ion_heap_query query;
		static const struct ion_heap_data heaps[] = {
			{ .name = "ion_system_heap", .type = 0, .heap_id = 0 },
			{ .name = "ion_mm_heap",     .type = 0, .heap_id = 1 },
		};
		u32 nr = ARRAY_SIZE(heaps);

		if (copy_from_user(&query, (void __user *)arg, sizeof(query)))
			return -EFAULT;

		if (query.heaps) {
			u32 copy_cnt = min_t(u32, query.cnt, nr);

			if (copy_to_user(u64_to_user_ptr(query.heaps), heaps,
					 copy_cnt * sizeof(*heaps)))
				return -EFAULT;
		}
		query.cnt = nr;
		if (copy_to_user((void __user *)arg, &query, sizeof(query)))
			return -EFAULT;
		return 0;
	}

	case ION_IOC_CUSTOM:
#ifdef CONFIG_COMPAT
	case COMPAT_ION_IOC_CUSTOM:
#endif
		/* Accept vendor multimedia custom/cache-sync calls */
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
