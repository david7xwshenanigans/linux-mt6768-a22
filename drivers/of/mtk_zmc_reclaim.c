// SPDX-License-Identifier: GPL-2.0
/*
 * Reclaim MediaTek zone_movable_cma reserved memory on mainline kernels.
 *
 * MediaTek S-Boot (LK) and vendor DTBOs inject a 1 GiB
 * "mediatek,zone_movable_cma" reserved-memory node without the "reusable"
 * property, expecting downstream single_cma.c to return unused pages to the
 * page allocator. Mainline does not ship single_cma.c, so of_reserved_mem
 * otherwise pins that entire 1 GiB as permanently non-reusable memory.
 */

#define pr_fmt(fmt) "OF: reserved mem: " fmt

#include <linux/errno.h>
#include <linux/init.h>
#include <linux/of_reserved_mem.h>
#include <linux/printk.h>
#include <linux/sizes.h>

static int __init rmem_mtk_zmc_validate(unsigned long node, phys_addr_t *align)
{
	pr_info("skipping unused MediaTek zone_movable_cma allocation\n");
	return -EOPNOTSUPP;
}

static int __init rmem_mtk_zmc_init(unsigned long node,
				    struct reserved_mem *rmem)
{
	pr_info("reclaiming MediaTek zone_movable_cma %pa (%lu MiB)\n",
		&rmem->base, (unsigned long)(rmem->size / SZ_1M));
	return -EOPNOTSUPP;
}

static const struct reserved_mem_ops rmem_mtk_zmc_ops = {
	.node_validate	= rmem_mtk_zmc_validate,
	.node_init	= rmem_mtk_zmc_init,
};

RESERVEDMEM_OF_DECLARE(mtk_zmc_reclaim, "mediatek,zone_movable_cma",
		       &rmem_mtk_zmc_ops);
