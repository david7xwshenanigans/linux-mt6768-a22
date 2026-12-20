// SPDX-License-Identifier: GPL-2.0-only
/*
 * Silicon Mitus SM5714 MFD core driver for Samsung Galaxy A22 (SM-A225F).
 *
 * Manages the 0x49 register map shared by the charger and flash LED blocks
 * while remaining compatible with both stock DTBO nodes and mainline DTS.
 */

#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/mfd/core.h>
#include <linux/mfd/sm5714_a22.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/regmap.h>

static const struct regmap_config sm5714_a22_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
	.cache_type = REGCACHE_NONE,
};

static const struct mfd_cell sm5714_a22_cells[] = {
	{
		.name = "sm5714-charger",
		.of_compatible = "siliconmitus,sm5714-charger",
	},
};

static int sm5714_a22_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct sm5714_a22_dev *sm5714;
	unsigned int dev_id = 0;
	int ret;

	sm5714 = devm_kzalloc(dev, sizeof(*sm5714), GFP_KERNEL);
	if (!sm5714)
		return -ENOMEM;

	sm5714->dev = dev;
	sm5714->irq = client->irq;

	ret = devm_mutex_init(dev, &sm5714->op_lock);
	if (ret)
		return ret;

	sm5714->regmap = devm_regmap_init_i2c(client, &sm5714_a22_regmap_config);
	if (IS_ERR(sm5714->regmap))
		return dev_err_probe(dev, PTR_ERR(sm5714->regmap),
				     "failed to init regmap\n");

	ret = regmap_read(sm5714->regmap, SM5714_CHG_REG_DEVICEID, &dev_id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read DEVICEID\n");

	if ((dev_id & SM5714_DEVICEID_VENDOR_MASK) != SM5714_DEVICEID_SM5714) {
		dev_err(dev, "unexpected SM5714 DEVICEID: 0x%02x\n", dev_id);
		return -ENODEV;
	}

	sm5714->rev = (dev_id & SM5714_DEVICEID_REV_MASK) >> 3;
	i2c_set_clientdata(client, sm5714);

	/* Mask unused MFD interrupts initially so unserviced sources cannot storm */
	regmap_write(sm5714->regmap, SM5714_REG_INTMSK1, 0xff);
	regmap_write(sm5714->regmap, SM5714_REG_INTMSK1 + 1, 0xff);
	regmap_write(sm5714->regmap, SM5714_REG_INTMSK1 + 2, 0xff);
	regmap_write(sm5714->regmap, SM5714_REG_INTMSK1 + 3, 0xff);
	regmap_write(sm5714->regmap, SM5714_REG_INTMSK5, 0xff);

	ret = devm_mfd_add_devices(dev, PLATFORM_DEVID_NONE, sm5714_a22_cells,
				   ARRAY_SIZE(sm5714_a22_cells), NULL, 0, NULL);
	if (ret)
		return dev_err_probe(dev, ret, "failed to add MFD cells\n");

	ret = devm_of_platform_populate(dev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to populate OF children\n");

	dev_info(dev, "SM5714 MFD probed (rev=%u, id=0x%02x)\n",
		 sm5714->rev, dev_id);
	return 0;
}

static const struct of_device_id sm5714_a22_of_match[] = {
	{ .compatible = "siliconmitus,sm5714mfd" },
	{ .compatible = "siliconmitus,sm5714" },
	{ }
};
MODULE_DEVICE_TABLE(of, sm5714_a22_of_match);

static struct i2c_driver sm5714_a22_driver = {
	.driver = {
		.name = "sm5714-mfd-a22",
		.of_match_table = sm5714_a22_of_match,
	},
	.probe = sm5714_a22_probe,
};
module_i2c_driver(sm5714_a22_driver);

MODULE_DESCRIPTION("Silicon Mitus SM5714 MFD driver (Galaxy A22)");
MODULE_LICENSE("GPL");
