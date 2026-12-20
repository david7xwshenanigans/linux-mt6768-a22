/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_MTK_HIBERNATE_DPM_H_
#define _COMPAT_MTK_HIBERNATE_DPM_H_

#include <linux/device.h>

#define ID_M_CONNSYS	0x20

static inline void register_swsusp_restore_noirq_func(unsigned int id,
						      int (*func)(struct device *dev),
						      struct device *dev)
{
	(void)id;
	(void)func;
	(void)dev;
}

static inline void unregister_swsusp_restore_noirq_func(unsigned int id)
{
	(void)id;
}

#endif
