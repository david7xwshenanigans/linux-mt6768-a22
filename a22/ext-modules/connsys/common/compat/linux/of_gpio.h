/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_LINUX_OF_GPIO_H_
#define _COMPAT_LINUX_OF_GPIO_H_

#include <linux/of.h>
#include <linux/gpio/consumer.h>

static inline int of_get_named_gpio(const struct device_node *np,
				    const char *propname, int index)
{
	(void)np;
	(void)propname;
	(void)index;
	return -ENODEV;
}

static inline bool gpio_is_valid(int number)
{
	return number >= 0;
}

#endif
