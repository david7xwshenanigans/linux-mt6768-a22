/*
 * RAMLOG Early Console - Persistent DRAM logging for boot triage
 *
 * Dual-target persistent DRAM console for Samsung Galaxy A22 (MT6768):
 *  1) Samsung sec_log ring at 0x46C00000 (2 MiB) with Samsung's 12-byte
 *     footer (head, pos, LOGM magic) so TWRP/stock sec_log.c automatically
 *     copies it to 0x46E00000 and exposes /proc/last_kmsg on the next boot.
 *     During early boot, the previous boot's 0x46C00000 log is preserved into
 *     0x46E00000 and exposed via /proc/last_kmsg on mainline as well.
 *  2) MediaTek ramlog window at 0x4D060000 (512 KiB), preserving the 32-byte
 *     head.S checkpoint header at +0..+31 and writing kernel logs starting at
 *     +32 so TWRP /proc/ramlog_kmsg captures both head.S checkpoints and full
 *     kernel printk output across the entire boot.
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
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <asm/early_ioremap.h>

#define SEC_LOG_PADDR		0x46C00000UL
#define SEC_LOG_SIZE		0x00200000UL /* 2 MiB */
#define SEC_LOG_FOOTER_SIZE	12UL
#define SEC_LOG_DATA_SIZE	(SEC_LOG_SIZE - SEC_LOG_FOOTER_SIZE)
#define SEC_LOG_HEAD_OFF	(SEC_LOG_SIZE - 12UL)
#define SEC_LOG_POS_OFF		(SEC_LOG_SIZE - 8UL)
#define SEC_LOG_MAG_OFF		(SEC_LOG_SIZE - 4UL)
#define SEC_LOG_MAGIC		0x4D474F4CUL /* "LOGM" */

#define SEC_LASTKLOG_PADDR	0x46E00000UL
#define SEC_LASTKLOG_SIZE	0x00200000UL /* 2 MiB */

#define MTK_RAMLOG_PADDR	0x4D060000UL
#define MTK_RAMLOG_SIZE		0x00080000UL /* 512 KiB */
#define MTK_RAMLOG_HDR_SIZE	32UL
#define MTK_RAMLOG_MAGIC	0x544F4F42UL /* "BOOT" */

#define RAMLOG_EARLY_SIZE	0x00040000UL /* 256 KiB early_ioremap window */
#define RAMLOG_COPY_CHUNK	0x00020000UL /* 128 KiB copy chunk */

static void __iomem *ramlog_sec_base;
static void __iomem *ramlog_sec_footer; /* last page of 0x46C00000 during early */
static void __iomem *ramlog_mtk_base;

static unsigned long ramlog_sec_cap = RAMLOG_EARLY_SIZE;
static unsigned long ramlog_mtk_cap = RAMLOG_EARLY_SIZE;
static u32 ramlog_sec_pos;
static u32 ramlog_sec_head;
static unsigned long ramlog_mtk_pos;
static bool ramlog_early_active;

/* Saved previous boot metadata from 0x46C00000 before clearing */
static bool prev_log_valid;
static u32 prev_log_head;
static u32 prev_log_pos;

#ifdef CONFIG_PROC_FS
static char *last_kmsg_buf;
static size_t last_kmsg_len;
#endif

static DEFINE_RAW_SPINLOCK(ramlog_lock);

static void __iomem *ramlog_remap_reserved_nocache(phys_addr_t start,
						   phys_addr_t size)
{
	return ioremap_wc(start, size);
}

static inline void ramlog_update_sec_footer(void)
{
	void __iomem *ftr;

	if (ramlog_sec_footer) {
		/* Early mapping: last page of 0x46C00000 (offset 0x1FF000) */
		ftr = (char __iomem *)ramlog_sec_footer + (PAGE_SIZE - SEC_LOG_FOOTER_SIZE);
	} else if (ramlog_sec_base && ramlog_sec_cap == SEC_LOG_DATA_SIZE) {
		ftr = (char __iomem *)ramlog_sec_base + SEC_LOG_HEAD_OFF;
	} else {
		return;
	}

	writel(ramlog_sec_head, ftr);
	writel(ramlog_sec_pos, (char __iomem *)ftr + 4);
	writel(SEC_LOG_MAGIC, (char __iomem *)ftr + 8);
}

static void ramlog_write(struct console *con, const char *s, unsigned int n)
{
	unsigned long flags;
	unsigned int i;

	raw_spin_lock_irqsave(&ramlog_lock, flags);

	if (ramlog_sec_base && ramlog_sec_cap > 0) {
		for (i = 0; i < n; i++) {
			writeb(s[i], (char __iomem *)ramlog_sec_base + ramlog_sec_pos);
			ramlog_sec_pos++;
			if (ramlog_sec_pos >= ramlog_sec_cap) {
				ramlog_sec_pos = 0;
				ramlog_sec_head = 1;
			}
		}
		ramlog_update_sec_footer();
	}

	if (ramlog_mtk_base && ramlog_mtk_cap > MTK_RAMLOG_HDR_SIZE) {
		unsigned long data_cap = ramlog_mtk_cap - MTK_RAMLOG_HDR_SIZE;

		for (i = 0; i < n; i++) {
			writeb(s[i], (char __iomem *)ramlog_mtk_base +
			       MTK_RAMLOG_HDR_SIZE + ramlog_mtk_pos);
			ramlog_mtk_pos++;
			if (ramlog_mtk_pos >= data_cap)
				ramlog_mtk_pos = 0;
		}
	}

	wmb();
	raw_spin_unlock_irqrestore(&ramlog_lock, flags);
}

static void __init ramlog_early_preserve_prev(void)
{
	void __iomem *ftr_page;
	u32 head, pos, mag;
	unsigned long off;

	ftr_page = early_ioremap(SEC_LOG_PADDR + SEC_LOG_SIZE - PAGE_SIZE, PAGE_SIZE);
	if (!ftr_page)
		return;

	head = readl((char __iomem *)ftr_page + PAGE_SIZE - 12);
	pos  = readl((char __iomem *)ftr_page + PAGE_SIZE - 8);
	mag  = readl((char __iomem *)ftr_page + PAGE_SIZE - 4);
	early_iounmap(ftr_page, PAGE_SIZE);

	if (mag != SEC_LOG_MAGIC || pos > SEC_LOG_DATA_SIZE)
		return;

	prev_log_valid = true;
	prev_log_head = head ? 1 : 0;
	prev_log_pos = pos;

	/* Copy raw 2 MiB from 0x46C00000 -> 0x46E00000 in 128 KiB chunks */
	for (off = 0; off < SEC_LOG_SIZE; off += RAMLOG_COPY_CHUNK) {
		void __iomem *src = early_ioremap(SEC_LOG_PADDR + off, RAMLOG_COPY_CHUNK);
		void __iomem *dst = early_ioremap(SEC_LASTKLOG_PADDR + off, RAMLOG_COPY_CHUNK);

		if (src && dst) {
			unsigned long j;

			for (j = 0; j < RAMLOG_COPY_CHUNK; j += sizeof(u64))
				writeq(readq((char __iomem *)src + j),
				       (char __iomem *)dst + j);
		}
		if (dst)
			early_iounmap(dst, RAMLOG_COPY_CHUNK);
		if (src)
			early_iounmap(src, RAMLOG_COPY_CHUNK);
	}
	wmb();
}

static int __init ramlog_early_setup(struct earlycon_device *device,
				     const char *options)
{
	/* Preserve previous boot's sec_log (LK / prior kernel) to 0x46E00000 */
	ramlog_early_preserve_prev();

	ramlog_sec_base = early_ioremap(SEC_LOG_PADDR, RAMLOG_EARLY_SIZE);
	ramlog_sec_footer = early_ioremap(SEC_LOG_PADDR + SEC_LOG_SIZE - PAGE_SIZE,
					  PAGE_SIZE);
	ramlog_mtk_base = early_ioremap(MTK_RAMLOG_PADDR, RAMLOG_EARLY_SIZE);

	if (!ramlog_sec_base && !ramlog_mtk_base) {
		if (ramlog_sec_footer) {
			early_iounmap(ramlog_sec_footer, PAGE_SIZE);
			ramlog_sec_footer = NULL;
		}
		return -ENOMEM;
	}

	if (ramlog_sec_base) {
		memset_io(ramlog_sec_base, 0, RAMLOG_EARLY_SIZE);
		ramlog_sec_pos = 0;
		ramlog_sec_head = 0;
		ramlog_sec_cap = RAMLOG_EARLY_SIZE;
		ramlog_update_sec_footer();
	}

	if (ramlog_mtk_base) {
		/* Preserve 32-byte head.S checkpoint header; ensure magic is set */
		if (readl(ramlog_mtk_base) != MTK_RAMLOG_MAGIC)
			writel(MTK_RAMLOG_MAGIC, ramlog_mtk_base);
		memset_io((char __iomem *)ramlog_mtk_base + MTK_RAMLOG_HDR_SIZE,
			  0, RAMLOG_EARLY_SIZE - MTK_RAMLOG_HDR_SIZE);
		ramlog_mtk_pos = 0;
		ramlog_mtk_cap = RAMLOG_EARLY_SIZE;
	}

	wmb();
	ramlog_early_active = true;
	device->con->write = ramlog_write;
	return 0;
}

#ifdef CONFIG_PROC_FS
static void __init ramlog_snapshot_last_kmsg(void)
{
	void __iomem *prev_map;
	size_t len;

	if (!prev_log_valid)
		return;

	prev_map = ramlog_remap_reserved_nocache(SEC_LASTKLOG_PADDR, SEC_LASTKLOG_SIZE);
	if (!prev_map)
		return;

	len = prev_log_head ? SEC_LOG_DATA_SIZE : prev_log_pos;
	if (len > SEC_LOG_DATA_SIZE)
		len = SEC_LOG_DATA_SIZE;

	if (len > 0) {
		last_kmsg_buf = vmalloc(len);
		if (last_kmsg_buf) {
			if (prev_log_head) {
				size_t tail = SEC_LOG_DATA_SIZE - prev_log_pos;

				memcpy_fromio(last_kmsg_buf,
					      (char __iomem *)prev_map + prev_log_pos,
					      tail);
				memcpy_fromio(last_kmsg_buf + tail,
					      prev_map, prev_log_pos);
			} else {
				memcpy_fromio(last_kmsg_buf, prev_map, len);
			}
			last_kmsg_len = len;
		}
	}

	iounmap(prev_map);
}
#endif

static int __init ramlog_late_remap(void)
{
	void __iomem *old_sec_base;
	void __iomem *old_sec_footer;
	void __iomem *old_mtk_base;
	void __iomem *new_sec_base;
	void __iomem *new_mtk_base;
	unsigned long flags;

	if (!ramlog_early_active)
		return 0;

#ifdef CONFIG_PROC_FS
	ramlog_snapshot_last_kmsg();
#endif

	new_sec_base = ramlog_remap_reserved_nocache(SEC_LOG_PADDR, SEC_LOG_SIZE);
	new_mtk_base = ramlog_remap_reserved_nocache(MTK_RAMLOG_PADDR, MTK_RAMLOG_SIZE);

	if (new_sec_base) {
		memset_io((char __iomem *)new_sec_base + RAMLOG_EARLY_SIZE,
			  0, SEC_LOG_DATA_SIZE - RAMLOG_EARLY_SIZE);
	}
	if (new_mtk_base) {
		memset_io((char __iomem *)new_mtk_base + RAMLOG_EARLY_SIZE,
			  0, MTK_RAMLOG_SIZE - RAMLOG_EARLY_SIZE);
	}
	wmb();

	raw_spin_lock_irqsave(&ramlog_lock, flags);
	old_sec_base = ramlog_sec_base;
	old_sec_footer = ramlog_sec_footer;
	old_mtk_base = ramlog_mtk_base;

	ramlog_sec_base = new_sec_base;
	ramlog_sec_footer = NULL;
	ramlog_sec_cap = new_sec_base ? SEC_LOG_DATA_SIZE : 0;
	if (new_sec_base)
		ramlog_update_sec_footer();

	ramlog_mtk_base = new_mtk_base;
	ramlog_mtk_cap = new_mtk_base ? MTK_RAMLOG_SIZE : 0;
	wmb();
	raw_spin_unlock_irqrestore(&ramlog_lock, flags);

	/* Always unmap all early_ioremap slots to avoid early_ioremap leak warnings */
	if (old_sec_base)
		early_iounmap(old_sec_base, RAMLOG_EARLY_SIZE);
	if (old_sec_footer)
		early_iounmap(old_sec_footer, PAGE_SIZE);
	if (old_mtk_base)
		early_iounmap(old_mtk_base, RAMLOG_EARLY_SIZE);

	pr_info("ramlog: dual persistent console active (sec_log=0x%lx/2MiB, mtk_ramlog=0x%lx/512KiB)\n",
		SEC_LOG_PADDR, MTK_RAMLOG_PADDR);

	return 0;
}

#ifdef CONFIG_PROC_FS
static ssize_t ramlog_last_kmsg_read(struct file *file, char __user *buf,
				     size_t len, loff_t *offset)
{
	if (!last_kmsg_buf || !last_kmsg_len)
		return 0;

	return simple_read_from_buffer(buf, len, offset,
				       last_kmsg_buf, last_kmsg_len);
}

static const struct proc_ops ramlog_last_kmsg_proc_ops = {
	.proc_read = ramlog_last_kmsg_read,
	.proc_lseek = default_llseek,
};

static int __init ramlog_last_kmsg_init(void)
{
	struct proc_dir_entry *entry;

	if (!last_kmsg_buf || !last_kmsg_len)
		return 0;

	entry = proc_create("last_kmsg", 0444, NULL, &ramlog_last_kmsg_proc_ops);
	if (entry)
		proc_set_size(entry, last_kmsg_len);

	return 0;
}
late_initcall(ramlog_last_kmsg_init);
#endif

EARLYCON_DECLARE(ramlog, ramlog_early_setup);
postcore_initcall(ramlog_late_remap);
