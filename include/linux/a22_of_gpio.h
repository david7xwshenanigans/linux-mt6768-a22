/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Helper to request GPIOs referenced by legacy Samsung/MediaTek DTBO
 * property names (e.g. "sec,irq_gpio", "pn547,ven-gpio", "goodix,gpio_pwr")
 * using modern Linux 7.x gpio_desc APIs without deprecated of_gpio.h.
 */

#ifndef __LINUX_A22_OF_GPIO_H
#define __LINUX_A22_OF_GPIO_H

#include <linux/device.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>
#include <linux/gpio/machine.h>
#include <linux/of.h>
#include <linux/slab.h>

struct a22_of_gpio_res {
	struct gpio_desc *desc;
	struct gpio_device *gdev;
};

static inline void a22_of_gpio_release(void *data)
{
	struct a22_of_gpio_res *res = data;

	gpiochip_free_own_desc(res->desc);
	gpio_device_put(res->gdev);
	kfree(res);
}

static inline struct gpio_desc *
devm_a22_of_gpiod_get_optional(struct device *dev, const char *propname,
			       enum gpiod_flags dflags, const char *label)
{
	struct of_phandle_args args = {};
	struct a22_of_gpio_res *res;
	struct gpio_device *gdev;
	struct gpio_chip *gc;
	struct gpio_desc *desc;
	enum gpio_lookup_flags lflags = 0;
	int ret;

	if (!dev->of_node || !of_property_present(dev->of_node, propname))
		return NULL;

	ret = of_parse_phandle_with_args(dev->of_node, propname, "#gpio-cells",
					 0, &args);
	if (ret)
		return ERR_PTR(ret);

	gdev = gpio_device_find_by_fwnode(of_fwnode_handle(args.np));
	of_node_put(args.np);
	if (!gdev)
		return ERR_PTR(-EPROBE_DEFER);

	gc = gpio_device_get_chip(gdev);
	if (!gc || args.args_count < 1) {
		gpio_device_put(gdev);
		return ERR_PTR(-EINVAL);
	}

	if (args.args_count >= 2 && (args.args[1] & GPIO_ACTIVE_LOW))
		lflags |= GPIO_ACTIVE_LOW;

	desc = gpiochip_request_own_desc(gc, args.args[0], label, lflags, dflags);
	if (IS_ERR(desc)) {
		gpio_device_put(gdev);
		return desc;
	}

	res = kmalloc(sizeof(*res), GFP_KERNEL);
	if (!res) {
		gpiochip_free_own_desc(desc);
		gpio_device_put(gdev);
		return ERR_PTR(-ENOMEM);
	}

	res->desc = desc;
	res->gdev = gdev;
	ret = devm_add_action_or_reset(dev, a22_of_gpio_release, res);
	if (ret)
		return ERR_PTR(ret);

	return desc;
}

#endif /* __LINUX_A22_OF_GPIO_H */
