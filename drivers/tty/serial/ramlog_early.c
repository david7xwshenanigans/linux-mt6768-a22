/*
 * RAMLOG Early Console - Persistent DRAM logging for boot triage
 *
 * Implements full format compatibility with Samsung's sec_log / last_kmsg
 * architecture so that previous boot logs can be read by TWRP's stock
 * Samsung sec_log.c driver as well as mainline's /proc/last_kmsg.
 *
 * Layout at 0x46C00000 (SEC_LOG_PADDR, 2 MiB):
 *   0x000000..0x1FFFF3 : Log ring buffer text
 *   0x1FFFF4           : unsigned int sec_log_head (1 if wrapped, else 0)
 *   0x1FFFF8           : unsigned int sec_log_pos  (write cursor)
 *   0x1FFFFC           : unsigned int sec_log_mag  (0x4D474F4C "LOGM")
 *
 * Layout at 0x46E00000 (SEC_LASTKLOG_PADDR, 2 MiB):
 *   Target destination where old log is saved for /proc/last_kmsg
 */

#include <linux/console.h>
#include <linux/types.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/serial_core.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <asm/early_ioremap.h>

#define SEC_LOG_PADDR			0x46C00000UL
#define SEC_LOG_SIZE			0x00200000UL /* 2 MiB */
#define SEC_LASTKLOG_PADDR		0x46E00000UL
#define SEC_LASTKLOG_SIZE		0x00200000UL /* 2 MiB */
#define LOG_MAGIC			0x4D474F4CUL /* "LOGM" */

#define SEC_LOG_FOOTER_SIZE		12UL
#define SEC_LOG_TEXT_SIZE		(SEC_LOG_SIZE - SEC_LOG_FOOTER_SIZE)
#define SEC_LOG_EARLY_SIZE		0x00040000UL /* 256 KiB */

#define SEC_LOG_HEAD_OFFSET		(SEC_LOG_SIZE - 12)
#define SEC_LOG_POS_OFFSET		(SEC_LOG_SIZE - 8)
#define SEC_LOG_MAG_OFFSET		(SEC_LOG_SIZE - 4)

/* 4 KiB page containing the footer */
#define SEC_LOG_FOOTER_PAGE_PADDR	(SEC_LOG_PADDR + 0x1FF000UL)
#define FOOTER_IN_PAGE_OFFSET		0xFF4UL

static void __iomem *ramlog_base;
static void __iomem *ramlog_footer;
static unsigned long ramlog_idx;
static unsigned long ramlog_size = SEC_LOG_EARLY_SIZE;
static DEFINE_RAW_SPINLOCK(ramlog_lock);

static size_t last_kmsg_size;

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

/*
 * Console write callback.
 * Updates the circular buffer and Samsung sec_log metadata footer.
 */
static void ramlog_write(struct console *con, const char *s, unsigned int n)
{
	unsigned long flags;
	unsigned long size;
	unsigned int i;
	void __iomem *base;
	void __iomem *footer;

	raw_spin_lock_irqsave(&ramlog_lock, flags);
	base = ramlog_base;
	footer = ramlog_footer;
	size = ramlog_size;
	if (!base) {
		raw_spin_unlock_irqrestore(&ramlog_lock, flags);
		return;
	}

	for (i = 0; i < n; i++) {
		unsigned long offset = ramlog_idx % size;

		writeb(s[i], base + offset);
		ramlog_idx++;
	}

	/* Update Samsung sec_log footer: head, pos, magic */
	if (footer) {
		unsigned int pos = (unsigned int)(ramlog_idx % size);
		unsigned int head = (ramlog_idx >= size) ? 1 : 0;

		writel(head, footer);
		writel(pos, (char __iomem *)footer + 4);
		writel(LOG_MAGIC, (char __iomem *)footer + 8);
	}

	wmb();
	raw_spin_unlock_irqrestore(&ramlog_lock, flags);
}

/*
 * Early setup hook.
 * Preserves previous log if LOG_MAGIC is present, then sets up earlycon writer.
 */
static int __init ramlog_early_setup(struct earlycon_device *device,
				     const char *options)
{
	void __iomem *footer_page;
	unsigned int magic = 0;
	unsigned int old_head = 0;
	unsigned int old_pos = 0;

	/* Inspect previous boot footer state */
	footer_page = early_ioremap(SEC_LOG_FOOTER_PAGE_PADDR, PAGE_SIZE);
	if (footer_page) {
		old_head = readl(footer_page + FOOTER_IN_PAGE_OFFSET);
		old_pos = readl(footer_page + FOOTER_IN_PAGE_OFFSET + 4);
		magic = readl(footer_page + FOOTER_IN_PAGE_OFFSET + 8);
	}

	/* If previous boot had valid LOG_MAGIC, save old log to last_kmsg region */
	if (magic == LOG_MAGIC && old_pos < SEC_LOG_TEXT_SIZE) {
		void __iomem *old_log = early_ioremap(SEC_LOG_PADDR, SEC_LOG_EARLY_SIZE);

		if (old_log) {
			size_t copy_len = min_t(size_t, (size_t)old_pos, (size_t)SEC_LOG_EARLY_SIZE);
			void __iomem *lastk = early_ioremap(SEC_LASTKLOG_PADDR, SEC_LOG_EARLY_SIZE);

			if (lastk) {
				memcpy_fromio(lastk, old_log, copy_len);
				early_iounmap(lastk, SEC_LOG_EARLY_SIZE);
				last_kmsg_size = copy_len;
			}
			early_iounmap(old_log, SEC_LOG_EARLY_SIZE);
		}
	}

	/* Map early write window at 0x46C00000 */
	ramlog_base = early_ioremap(SEC_LOG_PADDR, SEC_LOG_EARLY_SIZE);
	if (!ramlog_base) {
		if (footer_page)
			early_iounmap(footer_page, PAGE_SIZE);
		return -ENOMEM;
	}

	memset_io(ramlog_base, 0, SEC_LOG_EARLY_SIZE);
	ramlog_idx = 0;
	ramlog_size = SEC_LOG_EARLY_SIZE;

	if (footer_page) {
		ramlog_footer = (char __iomem *)footer_page + FOOTER_IN_PAGE_OFFSET;
		writel(0, ramlog_footer);
		writel(0, (char __iomem *)ramlog_footer + 4);
		writel(LOG_MAGIC, (char __iomem *)ramlog_footer + 8);
	}

	device->con->write = ramlog_write;
	return 0;
}

static int __init ramlog_late_remap(void)
{
	void __iomem *old_base;
	void __iomem *old_footer_page;
	void __iomem *new_base;
	unsigned long flags;
	size_t extra_size;

	new_base = ramlog_remap_reserved_nocache(SEC_LOG_PADDR, SEC_LOG_SIZE);
	if (!new_base) {
		pr_warn("ramlog: late remap failed for 0x%lx\n", SEC_LOG_SIZE);
		return 0;
	}

	extra_size = SEC_LOG_TEXT_SIZE - SEC_LOG_EARLY_SIZE;
	memset_io((void __iomem *)((char __iomem *)new_base + SEC_LOG_EARLY_SIZE),
		  0, extra_size);
	wmb();

	raw_spin_lock_irqsave(&ramlog_lock, flags);
	old_base = ramlog_base;
	old_footer_page = ramlog_footer ?
		(void __iomem *)((unsigned long)ramlog_footer & PAGE_MASK) : NULL;

	ramlog_base = new_base;
	ramlog_size = SEC_LOG_TEXT_SIZE;
	ramlog_footer = (char __iomem *)new_base + SEC_LOG_HEAD_OFFSET;

	/* Initialize footer in full mapped window */
	writel((ramlog_idx >= SEC_LOG_TEXT_SIZE) ? 1 : 0, ramlog_footer);
	writel((unsigned int)(ramlog_idx % SEC_LOG_TEXT_SIZE),
	       (char __iomem *)ramlog_footer + 4);
	writel(LOG_MAGIC, (char __iomem *)ramlog_footer + 8);

	raw_spin_unlock_irqrestore(&ramlog_lock, flags);

	if (old_base)
		early_iounmap(old_base, SEC_LOG_EARLY_SIZE);
	if (old_footer_page)
		early_iounmap(old_footer_page, PAGE_SIZE);

	pr_info("ramlog: upgraded mapping to full 2 MiB at 0x%lx (Samsung sec_log compatible)\n",
		SEC_LOG_PADDR);

	return 0;
}

#ifdef CONFIG_PROC_FS
static ssize_t ramlog_last_kmsg_read(struct file *file, char __user *buf,
				     size_t len, loff_t *offset)
{
	void __iomem *lastk;
	loff_t pos = *offset;
	size_t count;
	char *tmp;

	if (!last_kmsg_size || pos >= last_kmsg_size)
		return 0;

	count = min_t(size_t, len, last_kmsg_size - pos);
	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;

	lastk = ioremap_wc(SEC_LASTKLOG_PADDR, last_kmsg_size);
	if (!lastk) {
		kfree(tmp);
		return -EFAULT;
	}

	memcpy_fromio(tmp, (char __iomem *)lastk + pos, count);
	iounmap(lastk);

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

	if (!last_kmsg_size)
		return 0;

	entry = proc_create("last_kmsg", 0444, NULL, &ramlog_last_kmsg_proc_ops);
	if (entry)
		proc_set_size(entry, last_kmsg_size);

	return 0;
}
late_initcall(ramlog_last_kmsg_init);
#endif

EARLYCON_DECLARE(ramlog, ramlog_early_setup);
postcore_initcall(ramlog_late_remap);
