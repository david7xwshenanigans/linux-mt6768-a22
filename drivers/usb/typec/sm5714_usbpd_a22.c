// SPDX-License-Identifier: GPL-2.0-only
/*
 * Silicon Mitus SM5714 USB Type-C / PD controller driver for Galaxy A22.
 *
 * Exposes standard /sys/class/typec/port0/{power_role,data_role,port_type}
 * matching android.hardware.usb@1.3-service.coral and mainline userspace.
 */

#include <linux/a22_of_gpio.h>
#include <linux/bits.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/usb/typec.h>

#define SM5714_PD_REG_INT1		0x01
#define SM5714_PD_REG_INT_MASK1		0x06
#define SM5714_PD_REG_STATUS1		0x0b
#define SM5714_PD_REG_STATUS2		0x0c
#define SM5714_PD_REG_STATUS3		0x0d
#define SM5714_PD_REG_FACTORY		0x18
#define SM5714_PD_REG_CC_STATUS		0x28
#define SM5714_PD_REG_CC_CNTL1		0x29
#define SM5714_PD_REG_CC_CNTL3		0x2b
#define SM5714_PD_REG_PD_CNTL1		0x38
#define SM5714_PD_REG_PD_CNTL2		0x39
#define SM5714_PD_REG_PROBE0		0xd0

#define SM5714_CC_ATTACH_MASK		GENMASK(2, 0)
#define SM5714_CC_ATTACH_SOURCE		1
#define SM5714_CC_ATTACH_SINK		2
#define SM5714_CC_ATTACH_AUDIO		3
#define SM5714_CC_ATTACH_DBG_SRC	4
#define SM5714_CC_ATTACH_DBG_SNK	5
#define SM5714_CC_CABLE_FLIP		BIT(5)

#define SM5714_CC_CNTL1_DRP		0x41
#define SM5714_CC_CNTL1_SNK		0x45
#define SM5714_CC_CNTL1_SRC		0x49

#define SM5714_STATUS3_WATER		BIT(0)

struct sm5714_usbpd {
	struct device *dev;
	struct regmap *regmap;
	struct gpio_desc *irq_gpio;
	struct typec_port *port;
	struct typec_partner *partner;
	struct mutex lock;
	int irq;
	bool attached;
};

static const struct regmap_config sm5714_usbpd_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
	.cache_type = REGCACHE_NONE,
};

static void sm5714_usbpd_sync_state(struct sm5714_usbpd *pd)
{
	unsigned int cc_stat = 0;
	unsigned int attach_type;
	struct typec_partner_desc desc = {};
	int ret;

	guard(mutex)(&pd->lock);

	ret = regmap_read(pd->regmap, SM5714_PD_REG_CC_STATUS, &cc_stat);
	if (ret)
		return;

	attach_type = cc_stat & SM5714_CC_ATTACH_MASK;
	if (attach_type == 0) {
		if (pd->partner) {
			typec_unregister_partner(pd->partner);
			pd->partner = NULL;
		}
		typec_set_orientation(pd->port, TYPEC_ORIENTATION_NONE);
		pd->attached = false;
		return;
	}

	typec_set_orientation(pd->port,
			      (cc_stat & SM5714_CC_CABLE_FLIP) ?
			      TYPEC_ORIENTATION_REVERSE :
			      TYPEC_ORIENTATION_NORMAL);

	if (attach_type == SM5714_CC_ATTACH_SOURCE ||
	    attach_type == SM5714_CC_ATTACH_DBG_SRC) {
		typec_set_pwr_role(pd->port, TYPEC_SINK);
		typec_set_data_role(pd->port, TYPEC_DEVICE);
	} else if (attach_type == SM5714_CC_ATTACH_SINK ||
		   attach_type == SM5714_CC_ATTACH_DBG_SNK) {
		typec_set_pwr_role(pd->port, TYPEC_SOURCE);
		typec_set_data_role(pd->port, TYPEC_HOST);
	}

	if (!pd->partner) {
		desc.usb_pd = 0;
		if (attach_type == SM5714_CC_ATTACH_AUDIO)
			desc.accessory = TYPEC_ACCESSORY_AUDIO;
		else if (attach_type == SM5714_CC_ATTACH_DBG_SRC ||
			 attach_type == SM5714_CC_ATTACH_DBG_SNK)
			desc.accessory = TYPEC_ACCESSORY_DEBUG;
		else
			desc.accessory = TYPEC_ACCESSORY_NONE;

		pd->partner = typec_register_partner(pd->port, &desc);
		if (IS_ERR(pd->partner))
			pd->partner = NULL;
	}

	pd->attached = true;
}

static irqreturn_t sm5714_usbpd_irq(int irq, void *data)
{
	struct sm5714_usbpd *pd = data;
	unsigned int dummy;
	int i;

	/* Reading INT1..INT5 clears latched interrupt bits */
	for (i = 0; i < 5; i++)
		regmap_read(pd->regmap, SM5714_PD_REG_INT1 + i, &dummy);

	sm5714_usbpd_sync_state(pd);
	return IRQ_HANDLED;
}

static int sm5714_usbpd_port_type_set(struct typec_port *port,
				      enum typec_port_type type)
{
	struct sm5714_usbpd *pd = typec_get_drvdata(port);
	u8 val;

	guard(mutex)(&pd->lock);

	switch (type) {
	case TYPEC_PORT_SRC:
		val = SM5714_CC_CNTL1_SRC;
		break;
	case TYPEC_PORT_SNK:
		val = SM5714_CC_CNTL1_SNK;
		break;
	case TYPEC_PORT_DRP:
		val = SM5714_CC_CNTL1_DRP;
		break;
	default:
		return -EINVAL;
	}

	return regmap_write(pd->regmap, SM5714_PD_REG_CC_CNTL1, val);
}

static const struct typec_operations sm5714_usbpd_ops = {
	.port_type_set = sm5714_usbpd_port_type_set,
};

static int sm5714_usbpd_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct typec_capability cap = {};
	struct sm5714_usbpd *pd;
	unsigned int st = 0;
	int ret;

	pd = devm_kzalloc(dev, sizeof(*pd), GFP_KERNEL);
	if (!pd)
		return -ENOMEM;

	pd->dev = dev;
	pd->regmap = devm_regmap_init_i2c(client, &sm5714_usbpd_regmap_config);
	if (IS_ERR(pd->regmap))
		return dev_err_probe(dev, PTR_ERR(pd->regmap),
				     "failed to init regmap\n");

	ret = regmap_read(pd->regmap, SM5714_PD_REG_STATUS1, &st);
	if (ret)
		return dev_err_probe(dev, ret, "SM5714 USB-PD not responding\n");

	ret = devm_mutex_init(dev, &pd->lock);
	if (ret)
		return ret;

	pd->irq = client->irq;
	if (pd->irq <= 0) {
		pd->irq_gpio = devm_a22_of_gpiod_get_optional(dev,
							      "usbpd,usbpd_int",
							      GPIOD_IN,
							      "sm5714-usbpd-irq");
		if (IS_ERR(pd->irq_gpio))
			return PTR_ERR(pd->irq_gpio);
		if (pd->irq_gpio)
			pd->irq = gpiod_to_irq(pd->irq_gpio);
	}

	cap.type = TYPEC_PORT_DRP;
	cap.data = TYPEC_PORT_DRD;
	cap.revision = USB_TYPEC_REV_1_2;
	cap.pd_revision = 0x0300;
	cap.prefer_role = TYPEC_SINK;
	cap.orientation_aware = 1;
	cap.accessory[0] = TYPEC_ACCESSORY_AUDIO;
	cap.accessory[1] = TYPEC_ACCESSORY_DEBUG;
	cap.fwnode = dev_fwnode(dev);
	cap.driver_data = pd;
	cap.ops = &sm5714_usbpd_ops;

	pd->port = typec_register_port(dev, &cap);
	if (IS_ERR(pd->port))
		return dev_err_probe(dev, PTR_ERR(pd->port),
				     "failed to register Type-C port\n");

	i2c_set_clientdata(client, pd);
	sm5714_usbpd_sync_state(pd);

	if (pd->irq > 0) {
		ret = devm_request_threaded_irq(dev, pd->irq, NULL,
						sm5714_usbpd_irq,
						IRQF_TRIGGER_LOW | IRQF_ONESHOT,
						"sm5714-usbpd", pd);
		if (ret)
			dev_warn(dev, "failed to request USB-PD IRQ %d: %d\n",
				 pd->irq, ret);
	}

	dev_info(dev, "SM5714 Type-C/PD probed (status1=0x%02x)\n", st);
	return 0;
}

static void sm5714_usbpd_remove(struct i2c_client *client)
{
	struct sm5714_usbpd *pd = i2c_get_clientdata(client);

	if (pd->partner)
		typec_unregister_partner(pd->partner);
	if (pd->port)
		typec_unregister_port(pd->port);
}

static const struct of_device_id sm5714_usbpd_of_match[] = {
	{ .compatible = "sm5714-usbpd" },
	{ .compatible = "siliconmitus,sm5714-usbpd" },
	{ }
};
MODULE_DEVICE_TABLE(of, sm5714_usbpd_of_match);

static struct i2c_driver sm5714_usbpd_driver = {
	.driver = {
		.name = "sm5714-usbpd",
		.of_match_table = sm5714_usbpd_of_match,
	},
	.probe = sm5714_usbpd_probe,
	.remove = sm5714_usbpd_remove,
};
module_i2c_driver(sm5714_usbpd_driver);

MODULE_DESCRIPTION("Silicon Mitus SM5714 USB Type-C/PD driver (Galaxy A22)");
MODULE_LICENSE("GPL");
