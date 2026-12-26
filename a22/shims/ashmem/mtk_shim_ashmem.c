// SPDX-License-Identifier: GPL-2.0-only
/*
 * Out-of-tree ashmem ABI compatibility shim for SM-A225F (MT6768).
 *
 * Registers /dev/ashmem via mtk_shim_core backed by shmem_file_setup() with
 * stock-4.14 semantics: name/size/prot_mask management, mmap protection
 * enforcement, unpinned range tracking with shrinker-driven page purging,
 * compat32 ioctl translation, and trap logging for unhandled ioctls.
 *
 * Note: Built-in CONFIG_WMK_PATCH_ASHMEM_SHIM must be disabled when loading
 * this module at runtime.
 */

#include <linux/bitops.h>
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/falloc.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/limits.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/personality.h>
#include <linux/shmem_fs.h>
#include <linux/shrinker.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/uio.h>
#include <linux/xarray.h>

#include "mtk_shim_core.h"
#include "ashmem_uapi_a22.h"

#define ASHMEM_SHIM_SUBSYS	"ashmem"
#define ASHMEM_SHIM_DEV		"ashmem"
#define ASHMEM_SHIM_VERSION	"1"

#define ASHMEM_NAME_PREFIX	"dev/ashmem/"
#define ASHMEM_NAME_PREFIX_LEN	(sizeof(ASHMEM_NAME_PREFIX) - 1)
#define ASHMEM_FULL_NAME_LEN	(ASHMEM_NAME_LEN + ASHMEM_NAME_PREFIX_LEN)

#define ASHMEM_PROT_MASK	(PROT_EXEC | PROT_READ | PROT_WRITE)

/* Gate 1 ABI size assertions against stock-4.14 UAPI */
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_SET_NAME, char[ASHMEM_NAME_LEN]);
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_GET_NAME, char[ASHMEM_NAME_LEN]);
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_SET_SIZE, size_t);
_Static_assert(_IOC_SIZE(ASHMEM_GET_SIZE) == 0,
	       "ioctl ABI size mismatch for ASHMEM_GET_SIZE");
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_SET_PROT_MASK, unsigned long);
_Static_assert(_IOC_SIZE(ASHMEM_GET_PROT_MASK) == 0,
	       "ioctl ABI size mismatch for ASHMEM_GET_PROT_MASK");
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_PIN, struct ashmem_pin);
MTK_SHIM_ASSERT_IOCTL_SIZE(ASHMEM_UNPIN, struct ashmem_pin);
_Static_assert(_IOC_SIZE(ASHMEM_GET_PIN_STATUS) == 0,
	       "ioctl ABI size mismatch for ASHMEM_GET_PIN_STATUS");
_Static_assert(_IOC_SIZE(ASHMEM_PURGE_ALL_CACHES) == 0,
	       "ioctl ABI size mismatch for ASHMEM_PURGE_ALL_CACHES");
#ifdef CONFIG_COMPAT
MTK_SHIM_ASSERT_IOCTL_SIZE(COMPAT_ASHMEM_SET_SIZE, compat_size_t);
MTK_SHIM_ASSERT_IOCTL_SIZE(COMPAT_ASHMEM_SET_PROT_MASK, unsigned int);
#endif

struct ashmem_area {
	char name[ASHMEM_FULL_NAME_LEN];
	struct list_head unpinned_list;
	struct file *file;
	size_t size;
	unsigned long prot_mask;
};

struct ashmem_range {
	struct list_head lru;
	struct list_head unpinned;
	struct ashmem_area *asma;
	size_t pgstart;
	size_t pgend;
	unsigned int purged;
};

/*
 * mtk_shim_core reserves filp->private_data for its miscdevice pointer,
 * so per-file ashmem_area state is indexed by (unsigned long)filp.
 */
static DEFINE_XARRAY(ashmem_files);
static DEFINE_MUTEX(ashmem_mutex);
static LIST_HEAD(ashmem_lru_list);
static unsigned long ashmem_lru_count;

static struct kmem_cache *ashmem_area_cachep __read_mostly;
static struct kmem_cache *ashmem_range_cachep __read_mostly;
static struct shrinker *ashmem_shrinker;

static inline unsigned long range_size(const struct ashmem_range *range)
{
	return range->pgend - range->pgstart + 1;
}

static inline bool range_on_lru(const struct ashmem_range *range)
{
	return range->purged == ASHMEM_NOT_PURGED;
}

static inline bool page_range_subsumes_range(const struct ashmem_range *range,
					     size_t start, size_t end)
{
	return (range->pgstart >= start) && (range->pgend <= end);
}

static inline bool page_range_subsumed_by_range(const struct ashmem_range *range,
						size_t start, size_t end)
{
	return (range->pgstart <= start) && (range->pgend >= end);
}

static inline bool page_in_range(const struct ashmem_range *range, size_t page)
{
	return (range->pgstart <= page) && (range->pgend >= page);
}

static inline bool page_range_in_range(const struct ashmem_range *range,
				       size_t start, size_t end)
{
	return page_in_range(range, start) || page_in_range(range, end) ||
	       page_range_subsumes_range(range, start, end);
}

static inline bool range_before_page(const struct ashmem_range *range,
				     size_t page)
{
	return range->pgend < page;
}

static inline void lru_add(struct ashmem_range *range)
{
	list_add_tail(&range->lru, &ashmem_lru_list);
	ashmem_lru_count += range_size(range);
}

static inline void lru_del(struct ashmem_range *range)
{
	list_del(&range->lru);
	ashmem_lru_count -= range_size(range);
}

static int range_alloc(struct ashmem_area *asma, struct list_head *insert_before,
		       unsigned int purged, size_t start, size_t end)
{
	struct ashmem_range *range;

	range = kmem_cache_zalloc(ashmem_range_cachep, GFP_KERNEL);
	if (unlikely(!range))
		return -ENOMEM;

	range->asma = asma;
	range->pgstart = start;
	range->pgend = end;
	range->purged = purged;

	list_add_tail(&range->unpinned, insert_before);

	if (range_on_lru(range))
		lru_add(range);

	return 0;
}

static void range_del(struct ashmem_range *range)
{
	list_del(&range->unpinned);
	if (range_on_lru(range))
		lru_del(range);
	kmem_cache_free(ashmem_range_cachep, range);
}

static inline void range_shrink(struct ashmem_range *range,
				size_t start, size_t end)
{
	size_t pre = range_size(range);

	range->pgstart = start;
	range->pgend = end;

	if (range_on_lru(range))
		ashmem_lru_count -= pre - range_size(range);
}

static inline unsigned long calc_vm_may_flags(unsigned long prot)
{
	return _calc_vm_trans(prot, PROT_READ,  VM_MAYREAD) |
	       _calc_vm_trans(prot, PROT_WRITE, VM_MAYWRITE) |
	       _calc_vm_trans(prot, PROT_EXEC,  VM_MAYEXEC);
}

static struct ashmem_area *ashmem_lookup(struct file *filp)
{
	return xa_load(&ashmem_files, (unsigned long)filp);
}

static int ashmem_open(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct ashmem_area *asma;
	int ret;

	if (!try_module_get(THIS_MODULE))
		return -ENODEV;

	ret = generic_file_open(file_inode(filp), filp);
	if (unlikely(ret))
		goto err_mod_put;

	asma = kmem_cache_zalloc(ashmem_area_cachep, GFP_KERNEL);
	if (unlikely(!asma)) {
		ret = -ENOMEM;
		goto err_mod_put;
	}

	INIT_LIST_HEAD(&asma->unpinned_list);
	memcpy(asma->name, ASHMEM_NAME_PREFIX, ASHMEM_NAME_PREFIX_LEN);
	asma->prot_mask = ASHMEM_PROT_MASK;

	ret = xa_err(xa_store(&ashmem_files, (unsigned long)filp, asma,
			      GFP_KERNEL));
	if (ret) {
		kmem_cache_free(ashmem_area_cachep, asma);
		goto err_mod_put;
	}

	return 0;

err_mod_put:
	module_put(THIS_MODULE);
	return ret;
}

static int ashmem_release(struct mtk_shim_dev *sdev, struct file *filp)
{
	struct ashmem_area *asma;
	struct ashmem_range *range, *next;

	asma = xa_erase(&ashmem_files, (unsigned long)filp);
	if (asma) {
		mutex_lock(&ashmem_mutex);
		list_for_each_entry_safe(range, next, &asma->unpinned_list,
					 unpinned)
			range_del(range);
		mutex_unlock(&ashmem_mutex);

		if (asma->file)
			fput(asma->file);
		kmem_cache_free(ashmem_area_cachep, asma);
	}

	module_put(THIS_MODULE);
	return 0;
}

static ssize_t ashmem_read(struct mtk_shim_dev *sdev, struct file *filp,
			   char __user *buf, size_t count, loff_t *ppos)
{
	struct ashmem_area *asma = ashmem_lookup(filp);
	struct file *vmfile;
	struct iov_iter iter;
	ssize_t ret;

	if (!asma)
		return -EBADF;

	mutex_lock(&ashmem_mutex);
	if (asma->size == 0) {
		mutex_unlock(&ashmem_mutex);
		return 0;
	}
	if (!asma->file) {
		mutex_unlock(&ashmem_mutex);
		return -EBADF;
	}
	vmfile = get_file(asma->file);
	mutex_unlock(&ashmem_mutex);

	ret = import_ubuf(ITER_DEST, buf, count, &iter);
	if (!ret)
		ret = vfs_iter_read(vmfile, &iter, ppos, 0);

	fput(vmfile);
	return ret;
}

static ssize_t ashmem_write(struct mtk_shim_dev *sdev, struct file *filp,
			    const char __user *buf, size_t count, loff_t *ppos)
{
	return -EINVAL;
}

static int ashmem_mmap(struct mtk_shim_dev *sdev, struct file *filp,
		       struct vm_area_struct *vma)
{
	struct ashmem_area *asma = ashmem_lookup(filp);
	size_t req_len, req_off, aligned;
	int ret = 0;

	if (!asma)
		return -EBADF;

	mutex_lock(&ashmem_mutex);

	if (unlikely(!asma->size)) {
		ret = -EINVAL;
		goto out;
	}

	aligned = PAGE_ALIGN(asma->size);
	req_len = vma->vm_end - vma->vm_start;
	if (vma->vm_pgoff > (aligned >> PAGE_SHIFT)) {
		ret = -EINVAL;
		goto out;
	}
	req_off = vma->vm_pgoff << PAGE_SHIFT;
	if (req_len > aligned - req_off) {
		ret = -EINVAL;
		goto out;
	}

	if (unlikely((vma->vm_flags & ~calc_vm_prot_bits(asma->prot_mask, 0)) &
		     calc_vm_prot_bits(ASHMEM_PROT_MASK, 0))) {
		ret = -EPERM;
		goto out;
	}
	/*
	 * Linux 7.4 mmap_validate() rejects clearing VM_MAYWRITE on mm-managed
	 * shmem mappings with WARN_ON_ONCE + -EINVAL. Active write mappings
	 * are already blocked with -EPERM above; clear only non-MAYWRITE bits.
	 */
	vm_flags_clear(vma, calc_vm_may_flags(~asma->prot_mask) & ~VM_MAYWRITE);

	if (!asma->file) {
		const char *name = ASHMEM_NAME_DEF;
		struct file *vmfile;

		if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0')
			name = asma->name;

		vmfile = shmem_file_setup(name, asma->size, EMPTY_VMA_FLAGS);
		if (IS_ERR(vmfile)) {
			ret = PTR_ERR(vmfile);
			goto out;
		}
		vmfile->f_mode |= FMODE_LSEEK;
		asma->file = vmfile;
	}

	ret = vfs_mmap(asma->file, vma);
	if (ret)
		goto out;

	vma_set_file(vma, asma->file);

out:
	mutex_unlock(&ashmem_mutex);
	return ret;
}

static unsigned long ashmem_shrink_count(struct shrinker *shrink,
					 struct shrink_control *sc)
{
	unsigned long count = READ_ONCE(ashmem_lru_count);

	return count ? count : SHRINK_EMPTY;
}

static unsigned long ashmem_shrink_scan(struct shrinker *shrink,
					struct shrink_control *sc)
{
	struct ashmem_range *range, *next;
	unsigned long freed = 0;

	if (!(sc->gfp_mask & __GFP_FS))
		return SHRINK_STOP;

	if (sc->nr_to_scan == 0)
		return 0;

	if (!mutex_trylock(&ashmem_mutex))
		return SHRINK_STOP;

	list_for_each_entry_safe(range, next, &ashmem_lru_list, lru) {
		loff_t start = (loff_t)range->pgstart * PAGE_SIZE;
		loff_t end = (loff_t)(range->pgend + 1) * PAGE_SIZE;
		int err;

		err = vfs_fallocate(range->asma->file,
				    FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE,
				    start, end - start);
		if (err)
			break;

		range->purged = ASHMEM_WAS_PURGED;
		lru_del(range);

		freed += range_size(range);
		if (--sc->nr_to_scan == 0)
			break;
	}

	mutex_unlock(&ashmem_mutex);
	return freed;
}

static int ashmem_set_name(struct ashmem_area *asma, void __user *name)
{
	char local_name[ASHMEM_NAME_LEN];
	long len;
	int ret = 0;

	len = strncpy_from_user(local_name, name, ASHMEM_NAME_LEN);
	if (len < 0)
		return (int)len;
	if (len == ASHMEM_NAME_LEN)
		local_name[ASHMEM_NAME_LEN - 1] = '\0';

	mutex_lock(&ashmem_mutex);
	if (unlikely(asma->file))
		ret = -EINVAL;
	else
		strscpy(asma->name + ASHMEM_NAME_PREFIX_LEN, local_name,
			ASHMEM_NAME_LEN);
	mutex_unlock(&ashmem_mutex);

	return ret;
}

static int ashmem_get_name(struct ashmem_area *asma, void __user *name)
{
	char local_name[ASHMEM_NAME_LEN];
	size_t len;

	mutex_lock(&ashmem_mutex);
	if (asma->name[ASHMEM_NAME_PREFIX_LEN] != '\0') {
		len = strlen(asma->name + ASHMEM_NAME_PREFIX_LEN) + 1;
		memcpy(local_name, asma->name + ASHMEM_NAME_PREFIX_LEN, len);
	} else {
		len = sizeof(ASHMEM_NAME_DEF);
		memcpy(local_name, ASHMEM_NAME_DEF, len);
	}
	mutex_unlock(&ashmem_mutex);

	if (unlikely(copy_to_user(name, local_name, len)))
		return -EFAULT;

	return 0;
}

static int ashmem_set_prot_mask(struct ashmem_area *asma, unsigned long prot)
{
	int ret = 0;

	mutex_lock(&ashmem_mutex);
	if (unlikely((asma->prot_mask & prot) != prot)) {
		ret = -EINVAL;
		goto out;
	}

	if ((prot & PROT_READ) && (current->personality & READ_IMPLIES_EXEC))
		prot |= PROT_EXEC;

	asma->prot_mask = prot;

out:
	mutex_unlock(&ashmem_mutex);
	return ret;
}

static int ashmem_do_pin(struct ashmem_area *asma, size_t pgstart, size_t pgend)
{
	struct ashmem_range *range, *next;
	int ret = ASHMEM_NOT_PURGED;

	list_for_each_entry_safe(range, next, &asma->unpinned_list, unpinned) {
		if (range_before_page(range, pgstart))
			break;

		if (!page_range_in_range(range, pgstart, pgend))
			continue;

		ret |= range->purged;

		if (page_range_subsumes_range(range, pgstart, pgend)) {
			range_del(range);
			continue;
		}

		if (range->pgstart >= pgstart) {
			range_shrink(range, pgend + 1, range->pgend);
			continue;
		}

		if (range->pgend <= pgend) {
			range_shrink(range, range->pgstart, pgstart - 1);
			continue;
		}

		if (range_alloc(asma, &range->unpinned, range->purged,
				pgend + 1, range->pgend))
			return -ENOMEM;

		range_shrink(range, range->pgstart, pgstart - 1);
		break;
	}

	return ret;
}

static int ashmem_do_unpin(struct ashmem_area *asma, size_t pgstart,
			   size_t pgend)
{
	struct ashmem_range *range, *next;
	struct list_head *insert_before;
	unsigned int purged = ASHMEM_NOT_PURGED;

restart:
	insert_before = &asma->unpinned_list;
	list_for_each_entry_safe(range, next, &asma->unpinned_list, unpinned) {
		if (range_before_page(range, pgstart)) {
			insert_before = &range->unpinned;
			break;
		}

		if (page_range_subsumed_by_range(range, pgstart, pgend))
			return 0;

		if (page_range_in_range(range, pgstart, pgend)) {
			pgstart = min(range->pgstart, pgstart);
			pgend = max(range->pgend, pgend);
			purged |= range->purged;
			range_del(range);
			goto restart;
		}
	}

	return range_alloc(asma, insert_before, purged, pgstart, pgend);
}

static int ashmem_do_get_pin_status(struct ashmem_area *asma, size_t pgstart,
				    size_t pgend)
{
	struct ashmem_range *range;
	int ret = ASHMEM_IS_PINNED;

	list_for_each_entry(range, &asma->unpinned_list, unpinned) {
		if (range_before_page(range, pgstart))
			break;
		if (page_range_in_range(range, pgstart, pgend)) {
			ret = ASHMEM_IS_UNPINNED;
			break;
		}
	}

	return ret;
}

static int ashmem_pin_unpin(struct ashmem_area *asma, unsigned int cmd,
			    void __user *p)
{
	struct ashmem_pin pin;
	size_t aligned, off, len, pgstart, pgend;
	int ret = -EINVAL;

	if (unlikely(copy_from_user(&pin, p, sizeof(pin))))
		return -EFAULT;

	off = pin.offset;
	len = pin.len;

	mutex_lock(&ashmem_mutex);

	if (unlikely(!asma->file))
		goto out_unlock;

	aligned = PAGE_ALIGN(asma->size);
	if (unlikely(off > aligned))
		goto out_unlock;

	if (!len)
		len = aligned - off;

	if (unlikely(!len))
		goto out_unlock;

	if (unlikely((off | len) & ~PAGE_MASK))
		goto out_unlock;

	if (unlikely(len > aligned - off))
		goto out_unlock;

	pgstart = off / PAGE_SIZE;
	pgend = pgstart + (len / PAGE_SIZE) - 1;

	switch (cmd) {
	case ASHMEM_PIN:
		ret = ashmem_do_pin(asma, pgstart, pgend);
		break;
	case ASHMEM_UNPIN:
		ret = ashmem_do_unpin(asma, pgstart, pgend);
		break;
	case ASHMEM_GET_PIN_STATUS:
		ret = ashmem_do_get_pin_status(asma, pgstart, pgend);
		break;
	}

out_unlock:
	mutex_unlock(&ashmem_mutex);
	return ret;
}

static long ashmem_purge_all_caches(void)
{
	struct shrink_control sc = {
		.gfp_mask = GFP_KERNEL,
		.nr_to_scan = LONG_MAX,
	};
	unsigned long freed;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	freed = ashmem_shrink_scan(ashmem_shrinker, &sc);
	if (freed == SHRINK_STOP)
		return 0;

	return (long)freed;
}

static long ashmem_ioctl(struct mtk_shim_dev *sdev, struct file *filp,
			 unsigned int cmd, unsigned long arg)
{
	struct ashmem_area *asma = ashmem_lookup(filp);
	long ret = -ENOIOCTLCMD;

	if (!asma)
		return -EBADF;

#ifdef CONFIG_COMPAT
	if (cmd == COMPAT_ASHMEM_SET_SIZE) {
		cmd = ASHMEM_SET_SIZE;
		arg = (u32)arg;
	} else if (cmd == COMPAT_ASHMEM_SET_PROT_MASK) {
		cmd = ASHMEM_SET_PROT_MASK;
		arg = (u32)arg;
	}
#endif

	switch (cmd) {
	case ASHMEM_SET_NAME:
		ret = ashmem_set_name(asma, (void __user *)arg);
		break;
	case ASHMEM_GET_NAME:
		ret = ashmem_get_name(asma, (void __user *)arg);
		break;
	case ASHMEM_SET_SIZE:
		ret = -EINVAL;
		if (arg > SIZE_MAX - PAGE_SIZE + 1)
			break;
		mutex_lock(&ashmem_mutex);
		if (!asma->file) {
			asma->size = (size_t)arg;
			ret = 0;
		}
		mutex_unlock(&ashmem_mutex);
		break;
	case ASHMEM_GET_SIZE:
		mutex_lock(&ashmem_mutex);
		ret = (long)asma->size;
		mutex_unlock(&ashmem_mutex);
		break;
	case ASHMEM_SET_PROT_MASK:
		ret = ashmem_set_prot_mask(asma, arg);
		break;
	case ASHMEM_GET_PROT_MASK:
		mutex_lock(&ashmem_mutex);
		ret = (long)asma->prot_mask;
		mutex_unlock(&ashmem_mutex);
		break;
	case ASHMEM_PIN:
	case ASHMEM_UNPIN:
	case ASHMEM_GET_PIN_STATUS:
		ret = ashmem_pin_unpin(asma, cmd, (void __user *)arg);
		break;
	case ASHMEM_PURGE_ALL_CACHES:
		ret = ashmem_purge_all_caches();
		break;
	default:
		ret = -ENOIOCTLCMD;
		break;
	}

	return ret;
}

static struct mtk_shim_subsys ashmem_subsys = {
	.name = ASHMEM_SHIM_SUBSYS,
	.version = ASHMEM_SHIM_VERSION,
};

static struct mtk_shim_dev ashmem_dev = {
	.subsys = ASHMEM_SHIM_SUBSYS,
	.dev_name = ASHMEM_SHIM_DEV,
	.mode = 0666,
	.open = ashmem_open,
	.release = ashmem_release,
	.read = ashmem_read,
	.write = ashmem_write,
	.mmap = ashmem_mmap,
	.ioctl = ashmem_ioctl,
};

static int __init ashmem_shim_init(void)
{
	int ret;

	ashmem_area_cachep = kmem_cache_create("mtk_shim_ashmem_area",
					       sizeof(struct ashmem_area),
					       0, 0, NULL);
	if (!ashmem_area_cachep)
		return -ENOMEM;

	ashmem_range_cachep = kmem_cache_create("mtk_shim_ashmem_range",
						sizeof(struct ashmem_range),
						0, 0, NULL);
	if (!ashmem_range_cachep) {
		ret = -ENOMEM;
		goto err_range_cache;
	}

	ashmem_shrinker = shrinker_alloc(0, "mtk-shim-ashmem");
	if (!ashmem_shrinker) {
		ret = -ENOMEM;
		goto err_shrinker_alloc;
	}
	ashmem_shrinker->count_objects = ashmem_shrink_count;
	ashmem_shrinker->scan_objects = ashmem_shrink_scan;
	ashmem_shrinker->seeks = DEFAULT_SEEKS * 4;

	ret = mtk_shim_register_subsys(&ashmem_subsys);
	if (ret)
		goto err_subsys;

	ret = mtk_shim_register_dev(&ashmem_dev);
	if (ret)
		goto err_dev;

	shrinker_register(ashmem_shrinker);
	shim_info("ashmem: /dev/ashmem ready\n");
	return 0;

err_dev:
	mtk_shim_unregister_subsys(&ashmem_subsys);
err_subsys:
	shrinker_free(ashmem_shrinker);
	ashmem_shrinker = NULL;
err_shrinker_alloc:
	kmem_cache_destroy(ashmem_range_cachep);
	ashmem_range_cachep = NULL;
err_range_cache:
	kmem_cache_destroy(ashmem_area_cachep);
	ashmem_area_cachep = NULL;
	return ret;
}

static void __exit ashmem_shim_exit(void)
{
	mtk_shim_unregister_dev(&ashmem_dev);
	mtk_shim_unregister_subsys(&ashmem_subsys);

	if (ashmem_shrinker) {
		shrinker_free(ashmem_shrinker);
		ashmem_shrinker = NULL;
	}

	if (!xa_empty(&ashmem_files)) {
		shim_warn("ashmem: active handles remain on unload\n");
		return;
	}

	xa_destroy(&ashmem_files);
	kmem_cache_destroy(ashmem_range_cachep);
	kmem_cache_destroy(ashmem_area_cachep);
	shim_info("ashmem: unloaded\n");
}

module_init(ashmem_shim_init);
module_exit(ashmem_shim_exit);

MODULE_AUTHOR("SM-A225F bringup");
MODULE_DESCRIPTION("Android ashmem ABI compatibility shim (MT6768)");
MODULE_LICENSE("GPL");
