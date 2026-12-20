// SPDX-License-Identifier: GPL-2.0-only
/*
 * Out-of-tree ION ABI compatibility shim (/dev/ion) for SM-A225F (MT6768).
 *
 * Implements the stock-4.14 ION ioctl surface backed by mainline dma-buf
 * objects exported with order-0 zeroed system pages.  Because dma_heap_find()
 * and dma_heap_buffer_alloc() are not exported to modules on linux-mt6768,
 * allocations are exported directly through dma_buf_export() with full
 * sg_table, mmap, vmap, attachment, and cpu_access sync ops.
 *
 * Note: mtk_shim_core keeps filp->private_data pointing at its miscdevice,
 * so per-file ION client state is tracked in an internal list keyed by filp.
 */

#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/highmem.h>
#include <linux/idr.h>
#include <linux/iosys-map.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/log2.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#include "ion_uapi_a22.h"
#include "mtk_shim_core.h"

#define ION_SHIM_SUBSYS		"ion"
#define ION_SHIM_VERSION	"0.1"
#define ION_SHIM_DEV_NAME	"ion"

#define ION_SHIM_HEAP_SYSTEM_ID		0U
#define ION_SHIM_HEAP_SYSTEM_MASK	(1U << ION_SHIM_HEAP_SYSTEM_ID)
#define ION_SHIM_VALID_FLAGS		(ION_FLAG_CACHED | \
					 ION_FLAG_CACHED_NEEDS_SYNC | \
					 ION_FLAG_FREE_WITHOUT_DEFER)
#define ION_SHIM_MAX_ALLOC_PAGES	(256UL * 1024UL)

/* Gate 1 ABI verification: struct sizes and exact stock-4.14 arm64 cmds. */
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_ALLOC, struct ion_allocation_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_FREE, struct ion_handle_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_MAP, struct ion_fd_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_SHARE, struct ion_fd_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_IMPORT, struct ion_fd_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_CUSTOM, struct ion_custom_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_SYNC, struct ion_fd_data);
MTK_SHIM_ASSERT_IOCTL_SIZE(ION_IOC_HEAP_QUERY, struct ion_heap_query);

_Static_assert(sizeof(struct ion_heap_data) == 52,
	       "ion_heap_data ABI size mismatch");
_Static_assert(ION_IOC_ALLOC == 0xc0204900U, "ION_IOC_ALLOC cmd mismatch");
_Static_assert(ION_IOC_FREE == 0xc0044901U, "ION_IOC_FREE cmd mismatch");
_Static_assert(ION_IOC_MAP == 0xc0084902U, "ION_IOC_MAP cmd mismatch");
_Static_assert(ION_IOC_SHARE == 0xc0084904U, "ION_IOC_SHARE cmd mismatch");
_Static_assert(ION_IOC_IMPORT == 0xc0084905U, "ION_IOC_IMPORT cmd mismatch");
_Static_assert(ION_IOC_CUSTOM == 0xc0104906U, "ION_IOC_CUSTOM cmd mismatch");
_Static_assert(ION_IOC_SYNC == 0xc0084907U, "ION_IOC_SYNC cmd mismatch");
_Static_assert(ION_IOC_HEAP_QUERY == 0xc0184908U,
	       "ION_IOC_HEAP_QUERY cmd mismatch");

struct ion_shim_buf {
	struct kref ref;
	struct mutex lock;
	size_t len;
	unsigned int flags;
	struct sg_table sg_table;
	struct list_head attachments;
	void *vaddr;
	unsigned int vmap_cnt;
};

struct ion_shim_attachment {
	struct device *dev;
	struct sg_table table;
	struct list_head list;
	bool mapped;
};

struct ion_shim_handle {
	int id;
	unsigned int refcnt;
	struct ion_shim_buf *buf;
};

struct ion_shim_client {
	struct file *filp;
	struct list_head node;
	struct mutex lock;
	struct idr handles;
};

struct ion_shim_heap_desc {
	const char *name;
	__u32 type;
	__u32 heap_id;
};

static const struct ion_shim_heap_desc ion_shim_heaps[] = {
	{
		.name = "ion_system_heap",
		.type = ION_HEAP_TYPE_SYSTEM,
		.heap_id = ION_SHIM_HEAP_SYSTEM_ID,
	},
};

static DEFINE_MUTEX(ion_clients_lock);
static LIST_HEAD(ion_clients_list);

static void ion_shim_buf_destroy(struct kref *kref)
{
	struct ion_shim_buf *buf = container_of(kref, struct ion_shim_buf, ref);
	struct scatterlist *sg;
	unsigned int i;

	WARN_ON_ONCE(buf->vmap_cnt != 0);
	WARN_ON_ONCE(!list_empty(&buf->attachments));

	for_each_sgtable_sg(&buf->sg_table, sg, i)
		__free_page(sg_page(sg));

	sg_free_table(&buf->sg_table);
	kfree(buf);
}

static void ion_shim_buf_put(struct ion_shim_buf *buf)
{
	kref_put(&buf->ref, ion_shim_buf_destroy);
}

static int ion_shim_dup_sg_table(const struct sg_table *from,
				 struct sg_table *to)
{
	struct scatterlist *new_sg, *sg;
	unsigned int i;
	int ret;

	ret = sg_alloc_table(to, from->orig_nents, GFP_KERNEL);
	if (ret)
		return ret;

	new_sg = to->sgl;
	for_each_sgtable_sg(from, sg, i) {
		sg_set_page(new_sg, sg_page(sg), sg->length, sg->offset);
		new_sg = sg_next(new_sg);
	}

	return 0;
}

static int ion_shim_dmabuf_attach(struct dma_buf *dmabuf,
				  struct dma_buf_attachment *attachment)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	struct ion_shim_attachment *a;
	int ret;

	a = kzalloc(sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;

	ret = ion_shim_dup_sg_table(&buf->sg_table, &a->table);
	if (ret) {
		kfree(a);
		return ret;
	}

	a->dev = attachment->dev;
	INIT_LIST_HEAD(&a->list);
	a->mapped = false;
	attachment->priv = a;

	mutex_lock(&buf->lock);
	list_add(&a->list, &buf->attachments);
	mutex_unlock(&buf->lock);

	return 0;
}

static void ion_shim_dmabuf_detach(struct dma_buf *dmabuf,
				   struct dma_buf_attachment *attachment)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	struct ion_shim_attachment *a = attachment->priv;

	mutex_lock(&buf->lock);
	list_del(&a->list);
	mutex_unlock(&buf->lock);

	sg_free_table(&a->table);
	kfree(a);
}

static struct sg_table *
ion_shim_dmabuf_map(struct dma_buf_attachment *attachment,
		    enum dma_data_direction dir)
{
	struct ion_shim_attachment *a = attachment->priv;
	int ret;

	ret = dma_map_sgtable(attachment->dev, &a->table, dir, 0);
	if (ret)
		return ERR_PTR(ret);

	a->mapped = true;
	return &a->table;
}

static void ion_shim_dmabuf_unmap(struct dma_buf_attachment *attachment,
				  struct sg_table *table,
				  enum dma_data_direction dir)
{
	struct ion_shim_attachment *a = attachment->priv;

	a->mapped = false;
	dma_unmap_sgtable(attachment->dev, table, dir, 0);
}

static int ion_shim_dmabuf_begin_cpu(struct dma_buf *dmabuf,
				     enum dma_data_direction dir)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	struct ion_shim_attachment *a;

	mutex_lock(&buf->lock);
	if (buf->vmap_cnt)
		invalidate_kernel_vmap_range(buf->vaddr, buf->len);

	list_for_each_entry(a, &buf->attachments, list) {
		if (!a->mapped)
			continue;
		dma_sync_sgtable_for_cpu(a->dev, &a->table, dir);
	}
	mutex_unlock(&buf->lock);

	return 0;
}

static int ion_shim_dmabuf_end_cpu(struct dma_buf *dmabuf,
				   enum dma_data_direction dir)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	struct ion_shim_attachment *a;

	mutex_lock(&buf->lock);
	if (buf->vmap_cnt)
		flush_kernel_vmap_range(buf->vaddr, buf->len);

	list_for_each_entry(a, &buf->attachments, list) {
		if (!a->mapped)
			continue;
		dma_sync_sgtable_for_device(a->dev, &a->table, dir);
	}
	mutex_unlock(&buf->lock);

	return 0;
}

static int ion_shim_dmabuf_mmap(struct dma_buf *dmabuf,
				struct vm_area_struct *vma)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	unsigned long addr = vma->vm_start;
	unsigned long pgoff = vma->vm_pgoff;
	struct scatterlist *sg;
	pgprot_t prot;
	unsigned int i;
	int ret;

	prot = vma->vm_page_prot;
	if (!(buf->flags & ION_FLAG_CACHED))
		prot = pgprot_writecombine(prot);

	for_each_sgtable_sg(&buf->sg_table, sg, i) {
		unsigned long n = sg->length >> PAGE_SHIFT;

		if (pgoff < n)
			break;
		pgoff -= n;
	}

	for (; sg && addr < vma->vm_end; sg = sg_next(sg)) {
		unsigned long n = (sg->length >> PAGE_SHIFT) - pgoff;
		struct page *page = sg_page(sg) + pgoff;
		unsigned long size = n << PAGE_SHIFT;

		if (addr + size > vma->vm_end)
			size = vma->vm_end - addr;

		ret = remap_pfn_range(vma, addr, page_to_pfn(page), size, prot);
		if (ret)
			return ret;

		addr += size;
		pgoff = 0;
	}

	return 0;
}

static void *ion_shim_do_vmap(struct ion_shim_buf *buf)
{
	unsigned int npages = buf->len >> PAGE_SHIFT;
	struct page **pages;
	struct sg_page_iter piter;
	unsigned int idx = 0;
	void *vaddr;

	pages = vmalloc(array_size(npages, sizeof(*pages)));
	if (!pages)
		return ERR_PTR(-ENOMEM);

	for_each_sgtable_page(&buf->sg_table, &piter, 0) {
		if (WARN_ON_ONCE(idx >= npages))
			break;
		pages[idx++] = sg_page_iter_page(&piter);
	}

	vaddr = vmap(pages, idx, VM_MAP, PAGE_KERNEL);
	vfree(pages);
	if (!vaddr)
		return ERR_PTR(-ENOMEM);

	return vaddr;
}

static int ion_shim_dmabuf_vmap(struct dma_buf *dmabuf, struct iosys_map *map)
{
	struct ion_shim_buf *buf = dmabuf->priv;
	void *vaddr;
	int ret = 0;

	mutex_lock(&buf->lock);
	if (buf->vmap_cnt) {
		buf->vmap_cnt++;
		iosys_map_set_vaddr(map, buf->vaddr);
		goto out;
	}

	vaddr = ion_shim_do_vmap(buf);
	if (IS_ERR(vaddr)) {
		ret = PTR_ERR(vaddr);
		goto out;
	}

	buf->vaddr = vaddr;
	buf->vmap_cnt = 1;
	iosys_map_set_vaddr(map, buf->vaddr);
out:
	mutex_unlock(&buf->lock);
	return ret;
}

static void ion_shim_dmabuf_vunmap(struct dma_buf *dmabuf,
				   struct iosys_map *map)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	mutex_lock(&buf->lock);
	if (buf->vmap_cnt && !--buf->vmap_cnt) {
		vunmap(buf->vaddr);
		buf->vaddr = NULL;
	}
	mutex_unlock(&buf->lock);
	iosys_map_clear(map);
}

static void ion_shim_dmabuf_release(struct dma_buf *dmabuf)
{
	struct ion_shim_buf *buf = dmabuf->priv;

	ion_shim_buf_put(buf);
}

static const struct dma_buf_ops ion_shim_dmabuf_ops = {
	.attach = ion_shim_dmabuf_attach,
	.detach = ion_shim_dmabuf_detach,
	.map_dma_buf = ion_shim_dmabuf_map,
	.unmap_dma_buf = ion_shim_dmabuf_unmap,
	.begin_cpu_access = ion_shim_dmabuf_begin_cpu,
	.end_cpu_access = ion_shim_dmabuf_end_cpu,
	.mmap = ion_shim_dmabuf_mmap,
	.vmap = ion_shim_dmabuf_vmap,
	.vunmap = ion_shim_dmabuf_vunmap,
	.release = ion_shim_dmabuf_release,
};

static struct ion_shim_buf *ion_shim_buf_alloc(size_t len, unsigned int flags)
{
	struct ion_shim_buf *buf;
	struct scatterlist *sg;
	unsigned long npages = len >> PAGE_SHIFT;
	unsigned long i;
	int ret;

	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return ERR_PTR(-ENOMEM);

	kref_init(&buf->ref);
	mutex_init(&buf->lock);
	INIT_LIST_HEAD(&buf->attachments);
	buf->len = len;
	buf->flags = flags;

	ret = sg_alloc_table(&buf->sg_table, npages, GFP_KERNEL);
	if (ret) {
		kfree(buf);
		return ERR_PTR(ret);
	}

	sg = buf->sg_table.sgl;
	for (i = 0; i < npages; i++) {
		struct page *page = alloc_page(GFP_KERNEL | __GFP_ZERO);

		if (!page) {
			ret = -ENOMEM;
			goto err_pages;
		}
		sg_set_page(sg, page, PAGE_SIZE, 0);
		sg = sg_next(sg);
	}

	return buf;

err_pages:
	for_each_sgtable_sg(&buf->sg_table, sg, i) {
		if (!sg_page(sg))
			break;
		__free_page(sg_page(sg));
	}
	sg_free_table(&buf->sg_table);
	kfree(buf);
	return ERR_PTR(ret);
}

static struct ion_shim_client *ion_shim_find_client(struct file *filp)
{
	struct ion_shim_client *c;

	mutex_lock(&ion_clients_lock);
	list_for_each_entry(c, &ion_clients_list, node) {
		if (c->filp == filp) {
			mutex_unlock(&ion_clients_lock);
			return c;
		}
	}
	mutex_unlock(&ion_clients_lock);
	return NULL;
}

static void ion_shim_client_destroy(struct ion_shim_client *client)
{
	struct ion_shim_handle *handle;
	int id;

	mutex_lock(&client->lock);
	idr_for_each_entry(&client->handles, handle, id) {
		idr_remove(&client->handles, id);
		if (handle) {
			ion_shim_buf_put(handle->buf);
			kfree(handle);
		}
	}
	idr_destroy(&client->handles);
	mutex_unlock(&client->lock);
	kfree(client);
}

static struct ion_shim_handle *
ion_shim_handle_find_by_buf_locked(struct ion_shim_client *client,
				   struct ion_shim_buf *buf)
{
	struct ion_shim_handle *h;
	int id;

	idr_for_each_entry(&client->handles, h, id) {
		if (h && h->buf == buf)
			return h;
	}
	return NULL;
}

static int ion_shim_ioc_alloc(struct ion_shim_client *client,
			      unsigned long arg)
{
	struct ion_allocation_data data;
	struct ion_shim_buf *buf;
	struct ion_shim_handle *handle;
	unsigned long max_pages;
	unsigned long npages;
	size_t aligned_len;
	int id;

	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;

	if (!data.len || data.len > SIZE_MAX - (PAGE_SIZE - 1))
		return -EINVAL;

	if (data.align && !is_power_of_2(data.align))
		return -EINVAL;

	if (data.flags & ~ION_SHIM_VALID_FLAGS)
		return -EINVAL;

	if (!data.heap_id_mask)
		return -EINVAL;

	if (data.heap_id_mask != ~0U &&
	    !(data.heap_id_mask & ION_SHIM_HEAP_SYSTEM_MASK))
		return -ENODEV;

	aligned_len = PAGE_ALIGN(data.len);
	npages = aligned_len >> PAGE_SHIFT;
	max_pages = min_t(unsigned long, totalram_pages() / 2,
			  ION_SHIM_MAX_ALLOC_PAGES);
	if (!npages || npages > max_pages)
		return -ENOMEM;

	buf = ion_shim_buf_alloc(aligned_len, data.flags);
	if (IS_ERR(buf))
		return PTR_ERR(buf);

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle) {
		ion_shim_buf_put(buf);
		return -ENOMEM;
	}

	handle->refcnt = 1;
	handle->buf = buf;

	mutex_lock(&client->lock);
	id = idr_alloc(&client->handles, NULL, 1, 0, GFP_KERNEL);
	mutex_unlock(&client->lock);
	if (id < 0) {
		kfree(handle);
		ion_shim_buf_put(buf);
		return id;
	}

	handle->id = id;
	data.handle = id;

	if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
		mutex_lock(&client->lock);
		idr_remove(&client->handles, id);
		mutex_unlock(&client->lock);
		kfree(handle);
		ion_shim_buf_put(buf);
		return -EFAULT;
	}

	mutex_lock(&client->lock);
	idr_replace(&client->handles, handle, id);
	mutex_unlock(&client->lock);

	return 0;
}

static int ion_shim_ioc_free(struct ion_shim_client *client,
			     unsigned long arg)
{
	struct ion_handle_data data;
	struct ion_shim_handle *handle;

	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;

	if (data.handle <= 0)
		return -EINVAL;

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, data.handle);
	if (!handle) {
		mutex_unlock(&client->lock);
		return -EINVAL;
	}

	handle->refcnt--;
	if (!handle->refcnt) {
		idr_remove(&client->handles, data.handle);
		mutex_unlock(&client->lock);
		ion_shim_buf_put(handle->buf);
		kfree(handle);
		return 0;
	}
	mutex_unlock(&client->lock);

	return 0;
}

static int ion_shim_ioc_share_or_map(struct ion_shim_client *client,
				     unsigned long arg)
{
	DEFINE_DMA_BUF_EXPORT_INFO(exp_info);
	struct ion_fd_data data;
	struct ion_shim_handle *handle;
	struct ion_shim_buf *buf;
	struct dma_buf *dmabuf;
	int fd;

	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;

	if (data.handle <= 0)
		return -EINVAL;

	mutex_lock(&client->lock);
	handle = idr_find(&client->handles, data.handle);
	if (!handle) {
		mutex_unlock(&client->lock);
		return -EINVAL;
	}
	buf = handle->buf;
	kref_get(&buf->ref);
	mutex_unlock(&client->lock);

	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0) {
		ion_shim_buf_put(buf);
		return fd;
	}

	exp_info.ops = &ion_shim_dmabuf_ops;
	exp_info.size = buf->len;
	exp_info.flags = O_RDWR;
	exp_info.priv = buf;

	dmabuf = dma_buf_export(&exp_info);
	if (IS_ERR(dmabuf)) {
		put_unused_fd(fd);
		ion_shim_buf_put(buf);
		return PTR_ERR(dmabuf);
	}

	data.fd = fd;
	if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
		put_unused_fd(fd);
		dma_buf_put(dmabuf);
		return -EFAULT;
	}

	fd_install(fd, dmabuf->file);
	return 0;
}

static int ion_shim_ioc_import(struct ion_shim_client *client,
			       unsigned long arg)
{
	struct ion_fd_data data;
	struct dma_buf *dmabuf;
	struct ion_shim_buf *buf;
	struct ion_shim_handle *existing;
	struct ion_shim_handle *new_handle = NULL;
	int id;

	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;

	dmabuf = dma_buf_get(data.fd);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	if (dmabuf->ops != &ion_shim_dmabuf_ops) {
		dma_buf_put(dmabuf);
		return -EINVAL;
	}

	buf = dmabuf->priv;

	mutex_lock(&client->lock);
	existing = ion_shim_handle_find_by_buf_locked(client, buf);
	if (existing) {
		if (existing->refcnt == UINT_MAX) {
			mutex_unlock(&client->lock);
			dma_buf_put(dmabuf);
			return -EOVERFLOW;
		}
		existing->refcnt++;
		data.handle = existing->id;
		mutex_unlock(&client->lock);

		if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
			mutex_lock(&client->lock);
			existing = idr_find(&client->handles, data.handle);
			if (existing && existing->buf == buf) {
				existing->refcnt--;
				if (!existing->refcnt) {
					idr_remove(&client->handles,
						   data.handle);
					mutex_unlock(&client->lock);
					ion_shim_buf_put(existing->buf);
					kfree(existing);
					dma_buf_put(dmabuf);
					return -EFAULT;
				}
			}
			mutex_unlock(&client->lock);
			dma_buf_put(dmabuf);
			return -EFAULT;
		}

		dma_buf_put(dmabuf);
		return 0;
	}

	new_handle = kzalloc(sizeof(*new_handle), GFP_KERNEL);
	if (!new_handle) {
		mutex_unlock(&client->lock);
		dma_buf_put(dmabuf);
		return -ENOMEM;
	}

	id = idr_alloc(&client->handles, NULL, 1, 0, GFP_KERNEL);
	if (id < 0) {
		mutex_unlock(&client->lock);
		kfree(new_handle);
		dma_buf_put(dmabuf);
		return id;
	}

	kref_get(&buf->ref);
	new_handle->id = id;
	new_handle->refcnt = 1;
	new_handle->buf = buf;
	mutex_unlock(&client->lock);

	data.handle = id;
	if (copy_to_user((void __user *)arg, &data, sizeof(data))) {
		mutex_lock(&client->lock);
		idr_remove(&client->handles, id);
		mutex_unlock(&client->lock);
		kfree(new_handle);
		ion_shim_buf_put(buf);
		dma_buf_put(dmabuf);
		return -EFAULT;
	}

	mutex_lock(&client->lock);
	idr_replace(&client->handles, new_handle, id);
	mutex_unlock(&client->lock);

	dma_buf_put(dmabuf);
	return 0;
}

static int ion_shim_ioc_sync(unsigned long arg)
{
	struct ion_fd_data data;
	struct dma_buf *dmabuf;
	int ret;

	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;

	dmabuf = dma_buf_get(data.fd);
	if (IS_ERR(dmabuf))
		return PTR_ERR(dmabuf);

	if (dmabuf->ops != &ion_shim_dmabuf_ops) {
		dma_buf_put(dmabuf);
		return -EINVAL;
	}

	ret = dma_buf_begin_cpu_access(dmabuf, DMA_BIDIRECTIONAL);
	if (!ret)
		ret = dma_buf_end_cpu_access(dmabuf, DMA_BIDIRECTIONAL);

	dma_buf_put(dmabuf);
	return ret;
}

static int ion_shim_ioc_heap_query(unsigned long arg)
{
	struct ion_heap_query query;
	struct ion_heap_data __user *ubuf;
	struct ion_heap_data hdata;
	unsigned int heap_cnt = ARRAY_SIZE(ion_shim_heaps);
	unsigned int cnt;
	unsigned int i;

	if (copy_from_user(&query, (void __user *)arg, sizeof(query)))
		return -EFAULT;

	if (query.reserved0 || query.reserved1 || query.reserved2)
		return -EINVAL;

	ubuf = u64_to_user_ptr(query.heaps);
	if (!ubuf) {
		query.cnt = heap_cnt;
		if (copy_to_user((void __user *)arg, &query, sizeof(query)))
			return -EFAULT;
		return 0;
	}

	if (!query.cnt)
		return -EINVAL;

	cnt = min(query.cnt, heap_cnt);
	for (i = 0; i < cnt; i++) {
		memset(&hdata, 0, sizeof(hdata));
		strscpy(hdata.name, ion_shim_heaps[i].name, sizeof(hdata.name));
		hdata.type = ion_shim_heaps[i].type;
		hdata.heap_id = ion_shim_heaps[i].heap_id;

		if (copy_to_user(&ubuf[i], &hdata, sizeof(hdata)))
			return -EFAULT;
	}

	query.cnt = cnt;
	if (copy_to_user((void __user *)arg, &query, sizeof(query)))
		return -EFAULT;

	return 0;
}

static int ion_shim_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct ion_shim_client *client;

	(void)sdev;
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client) {
		module_put(THIS_MODULE);
		return -ENOMEM;
	}

	client->filp = filp;
	INIT_LIST_HEAD(&client->node);
	mutex_init(&client->lock);
	idr_init(&client->handles);

	mutex_lock(&ion_clients_lock);
	list_add(&client->node, &ion_clients_list);
	mutex_unlock(&ion_clients_lock);

	return 0;
}

static int ion_shim_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct ion_shim_client *client = NULL;
	struct ion_shim_client *c;

	(void)sdev;
	mutex_lock(&ion_clients_lock);
	list_for_each_entry(c, &ion_clients_list, node) {
		if (c->filp == filp) {
			list_del_init(&c->node);
			client = c;
			break;
		}
	}
	mutex_unlock(&ion_clients_lock);

	if (client)
		ion_shim_client_destroy(client);

	module_put(THIS_MODULE);
	return 0;
}

static long ion_shim_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			   unsigned int cmd, unsigned long arg)
{
	struct ion_shim_client *client;

	(void)sdev;
	client = ion_shim_find_client(filp);
	if (!client)
		return -EINVAL;

	switch (cmd) {
	case ION_IOC_ALLOC:
		return ion_shim_ioc_alloc(client, arg);
	case ION_IOC_FREE:
		return ion_shim_ioc_free(client, arg);
	case ION_IOC_MAP:
	case ION_IOC_SHARE:
		return ion_shim_ioc_share_or_map(client, arg);
	case ION_IOC_IMPORT:
		return ion_shim_ioc_import(client, arg);
	case ION_IOC_SYNC:
		return ion_shim_ioc_sync(arg);
	case ION_IOC_HEAP_QUERY:
		return ion_shim_ioc_heap_query(arg);
	case ION_IOC_CUSTOM: {
		struct ion_custom_data custom;

		if (copy_from_user(&custom, (void __user *)arg, sizeof(custom)))
			return -EFAULT;
		/* Fall through so mtk_shim_core logs unhandled custom ioctl. */
		return -ENOIOCTLCMD;
	}
	default:
		return -ENOIOCTLCMD;
	}
}

static struct mtk_shim_subsys ion_shim_subsys = {
	.name = ION_SHIM_SUBSYS,
	.version = ION_SHIM_VERSION,
};

static struct mtk_shim_dev ion_shim_dev = {
	.subsys = ION_SHIM_SUBSYS,
	.dev_name = ION_SHIM_DEV_NAME,
	.mode = 0666,
	.open = ion_shim_open,
	.release = ion_shim_release,
	.ioctl = ion_shim_ioctl,
};

static int __init ion_shim_init(void)
{
	int ret;

	ret = mtk_shim_register_subsys(&ion_shim_subsys);
	if (ret)
		return ret;

	ret = mtk_shim_register_dev(&ion_shim_dev);
	if (ret) {
		shim_err("ion: failed to register /dev/%s (%d)\n",
			 ION_SHIM_DEV_NAME, ret);
		mtk_shim_unregister_subsys(&ion_shim_subsys);
		return ret;
	}

	shim_info("ion: registered /dev/%s (dma-buf backed, %zu heap)\n",
		  ION_SHIM_DEV_NAME, ARRAY_SIZE(ion_shim_heaps));
	return 0;
}

static void __exit ion_shim_exit(void)
{
	struct ion_shim_client *c, *tmp;

	mtk_shim_unregister_dev(&ion_shim_dev);
	mtk_shim_unregister_subsys(&ion_shim_subsys);

	mutex_lock(&ion_clients_lock);
	list_for_each_entry_safe(c, tmp, &ion_clients_list, node) {
		list_del_init(&c->node);
		ion_shim_client_destroy(c);
	}
	mutex_unlock(&ion_clients_lock);
}

module_init(ion_shim_init);
module_exit(ion_shim_exit);

MODULE_IMPORT_NS("DMA_BUF");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("SM-A225F mainline ABI compat");
MODULE_DESCRIPTION("Stock-4.14 ION ABI shim backed by mainline dma-buf");
