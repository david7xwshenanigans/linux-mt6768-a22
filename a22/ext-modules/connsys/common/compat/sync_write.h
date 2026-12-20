/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_SYNC_WRITE_H_
#define _COMPAT_SYNC_WRITE_H_

#include <linux/io.h>
#include <asm/barrier.h>

#define mt_reg_sync_writel(v, a) \
	do { writel((v), (void __iomem *)(unsigned long)(a)); mb(); } while (0)
#define mt_reg_sync_writew(v, a) \
	do { writew((v), (void __iomem *)(unsigned long)(a)); mb(); } while (0)
#define mt_reg_sync_writeb(v, a) \
	do { writeb((v), (void __iomem *)(unsigned long)(a)); mb(); } while (0)

#define mt65xx_reg_sync_writel(v, a) mt_reg_sync_writel(v, a)
#define mt65xx_reg_sync_writew(v, a) mt_reg_sync_writew(v, a)
#define mt65xx_reg_sync_writeb(v, a) mt_reg_sync_writeb(v, a)

#endif
