/*
 * RAMLOG Early Console - Persistent DRAM logging for boot triage
 *
 * Writes to Samsung's sec_lastklog persistent DRAM window at 0x46E00000
 * and mirrors writes to the MediaTek pstore RAM console window at 0x4d060000.
 * Neither window is overwritten by Little Kernel during warm reboot or crash.
 */

#include <linux/console.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/serial_core.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <asm/early_ioremap.h>

#define SEC_LASTKLOG_PADDR	0x46E00000UL
#define SEC_LASTKLOG_SIZE	0x00200000UL /* 2 MiB */
#define MTK_RAMLOG_PADDR	0x4D060000UL
#define MTK_RAMLOG_SIZE		0x00080000UL /* 512 KiB */

#define RAMLOG_EARLY_SIZE	0x00040000UL /* 256 KiB */
#define RAMLOG_MAGIC		0x544F4F42UL /* "BOOT" */

static void __iomem *ramlog_base;
static void __iomem *ramlog_mtk_base;
static unsigned long ramlog_idx;
static unsigned long ramlog_size = RAMLOG_EARLY_SIZE;
static DEFINE_RAW_SPINLOCK(ramlog_lock);

static void __iomem *ramlog_remap_reserved_nocache(phys_addr_t start,
						   phys_addr_t size)
{
	unsigned long *pfns;
	phys_addr_t page_start;
	unsigned int page_count;
	unsigned int i;
	pgprot_t prot;
	void *vaddr;

	page_start = start - offset_in_page(start);
	page_count = DIV_ROUND_UP(size + offset_in_page(start), PAGE_SIZE);
	prot = pgprot_noncached(PAGE_KERNEL);

	pfns = kmalloc_array(page_count, sizeof(*pfns), GFP_KERNEL);
	if (!pfns)
		return NULL;

	for (i = 0; i < page_count; i++)
		pfns[i] = (page_start >> PAGE_SHIFT) + i;

	vaddr = vmap_pfn(pfns, page_count, prot);
	kfree(pfns);
	if (!vaddr)
		return NULL;

	return (void __iomem *)((char *)vaddr + offset_in_page(start));
}

static void ramlog_write(struct console *con, const char *s, unsigned int n)
{
	unsigned long flags;
	unsigned long size;
	unsigned int i;
	void __iomem *base;
	void __iomem *mtk_base;

	raw_spin_lock_irqsave(&ramlog_lock, flags);
	base = ramlog_base;
	mtk_base = ramlog_mtk_base;
	size = ramlog_size;
	if (!base || size <= 16) {
		raw_spin_unlock_irqrestore(&ramlog_lock, flags);
		return;
	}

	for (i = 0; i < n; i++) {
		unsigned long offset = 16 + (ramlog_idx % (size - 16));

		writeb(s[i], (char __iomem *)base + offset);
		if (mtk_base) {
			unsigned long mtk_offset = 16 + (ramlog_idx % (RAMLOG_EARLY_SIZE - 16));

			writeb(s[i], (char __iomem *)mtk_base + mtk_offset);
		}
		ramlog_idx++;
	}

	wmb();
	raw_spin_unlock_irqrestore(&ramlog_lock, flags);
}

static int __init ramlog_early_setup(struct earlycon_device *device,
				     const char *options)
{
	ramlog_base = early_ioremap(SEC_LASTKLOG_PADDR, RAMLOG_EARLY_SIZE);
	if (!ramlog_base)
		return -ENOMEM;

	/* Also mirror to MTK pstore window if early slot is available */
	ramlog_mtk_base = early_ioremap(MTK_RAMLOG_PADDR, RAMLOG_EARLY_SIZE);

	/* Write 'BOOT' signature at offset 0 */
	writel(RAMLOG_MAGIC, ramlog_base);
	if (ramlog_mtk_base)
		writel(RAMLOG_MAGIC, ramlog_mtk_base);

	ramlog_idx = 0;
	ramlog_size = RAMLOG_EARLY_SIZE;

	device->con->write = ramlog_write;
	return 0;
}

static int __init ramlog_late_remap(void)
{
	void __iomem *old_base;
	void __iomem *old_mtk_base;
	void __iomem *new_base;
	unsigned long flags;
	size_t extra_size;

	new_base = ramlog_remap_reserved_nocache(SEC_LASTKLOG_PADDR, SEC_LASTKLOG_SIZE);
	if (!new_base) {
		pr_warn("ramlog: late remap failed for 0x%lx\n", SEC_LASTKLOG_SIZE);
		return 0;
	}

	extra_size = SEC_LASTKLOG_SIZE - RAMLOG_EARLY_SIZE;
	memset_io((void __iomem *)((char __iomem *)new_base + RAMLOG_EARLY_SIZE),
		  0, extra_size);
	wmb();

	raw_spin_lock_irqsave(&ramlog_lock, flags);
	old_base = ramlog_base;
	old_mtk_base = ramlog_mtk_base;

	ramlog_base = new_base;
	ramlog_size = SEC_LASTKLOG_SIZE;
	ramlog_mtk_base = NULL;
	raw_spin_unlock_irqrestore(&ramlog_lock, flags);

	if (old_base)
		early_iounmap(old_base, RAMLOG_EARLY_SIZE);
	if (old_mtk_base)
		early_iounmap(old_mtk_base, RAMLOG_EARLY_SIZE);

	pr_info("ramlog: upgraded mapping to full 2 MiB at 0x%lx\n",
		SEC_LASTKLOG_PADDR);

	return 0;
}

#ifdef CONFIG_PROC_FS
static ssize_t ramlog_last_kmsg_read(struct file *file, char __user *buf,
				     size_t len, loff_t *offset)
{
	void __iomem *base;
	loff_t pos = *offset;
	size_t count;
	char *tmp;

	if (pos >= (SEC_LASTKLOG_SIZE - 16))
		return 0;

	count = min_t(size_t, len, (SEC_LASTKLOG_SIZE - 16) - pos);
	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;

	base = ioremap_wc(SEC_LASTKLOG_PADDR, SEC_LASTKLOG_SIZE);
	if (!base) {
		kfree(tmp);
		return -EFAULT;
	}

	memcpy_fromio(tmp, (char __iomem *)base + 16 + pos, count);
	iounmap(base);

	if (copy_to_user(buf, tmp, count)) {
		kfree(tmp);
		return -EFAULT;
	}

	kfree(tmp);
	*offset += count;
	return count;
}

static const struct proc_ops ramlog_last_kmsg_proc_ops = {
	.proc_read = ramlog_last_kmsg_read,
};

static int __init ramlog_last_kmsg_init(void)
{
	struct proc_dir_entry *entry;

	entry = proc_create("last_kmsg", 0444, NULL, &ramlog_last_kmsg_proc_ops);
	if (entry)
		proc_set_size(entry, SEC_LASTKLOG_SIZE - 16);

	return 0;
}
late_initcall(ramlog_last_kmsg_init);
#endif

EARLYCON_DECLARE(ramlog, ramlog_early_setup);
postcore_initcall(ramlog_late_remap);
