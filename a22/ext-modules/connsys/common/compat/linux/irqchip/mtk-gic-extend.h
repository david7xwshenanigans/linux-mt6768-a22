/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_LINUX_IRQCHIP_MTK_GIC_EXTEND_H_
#define _COMPAT_LINUX_IRQCHIP_MTK_GIC_EXTEND_H_

static inline void mt_irq_dump_status(unsigned int irq)
{
	(void)irq;
}

#endif
