// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S2MPB03 7-LDO camera sub-PMIC regulator driver for Galaxy A22.
 */

#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

#define S2MPB03_REG_PMIC_ID	0x00
#define S2MPB03_REG_STATUS	0x01
#define S2MPB03_REG_CTRL	0x02
#define S2MPB03_REG_LDO1_CTRL	0x03
#define S2MPB03_REG_LDO2_CTRL	0x04
#define S2MPB03_REG_LDO3_CTRL	0x05
#define S2MPB03_REG_LDO4_CTRL	0x06
#define S2MPB03_REG_LDO5_CTRL	0x07
#define S2MPB03_REG_LDO6_CTRL	0x08
#define S2MPB03_REG_LDO7_CTRL	0x09

#define S2MPB03_LDO_EN_MASK	0x80
#define S2MPB03_LDO_VSEL_MASK	0x3f
#define S2MPB03_LDO_N_VOLTAGES	64

enum {
	S2MPB03_LDO1 = 0,
	S2MPB03_LDO2,
	S2MPB03_LDO3,
	S2MPB03_LDO4,
	S2MPB03_LDO5,
	S2MPB03_LDO6,
	S2MPB03_LDO7,
	S2MPB03_NUM_LDOS,
};

static const struct regmap_config s2mpb03_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x0b,
	.cache_type = REGCACHE_NONE,
};

static const struct regulator_ops s2mpb03_ldo_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.is_enabled = regulator_is_enabled_regmap,
};

#define S2MPB03_LDO_DESC(_id, _name, _of_match, _reg, _min_uv, _step_uv) \
	[_id] = { \
		.name = _name, \
		.of_match = _of_match, \
		.regulators_node = "regulators", \
		.id = _id, \
		.type = REGULATOR_VOLTAGE, \
		.owner = THIS_MODULE, \
		.ops = &s2mpb03_ldo_ops, \
		.n_voltages = S2MPB03_LDO_N_VOLTAGES, \
		.min_uV = _min_uv, \
		.uV_step = _step_uv, \
		.vsel_reg = _reg, \
		.vsel_mask = S2MPB03_LDO_VSEL_MASK, \
		.enable_reg = _reg, \
		.enable_mask = S2MPB03_LDO_EN_MASK, \
	}

static const struct regulator_desc s2mpb03_ldo_descs[S2MPB03_NUM_LDOS] = {
	S2MPB03_LDO_DESC(S2MPB03_LDO1, "LDO1", "s2mpb03-ldo1",
			 S2MPB03_REG_LDO1_CTRL, 700000, 12500),
	S2MPB03_LDO_DESC(S2MPB03_LDO2, "LDO2", "s2mpb03-ldo2",
			 S2MPB03_REG_LDO2_CTRL, 700000, 12500),
	S2MPB03_LDO_DESC(S2MPB03_LDO3, "LDO3", "s2mpb03-ldo3",
			 S2MPB03_REG_LDO3_CTRL, 700000, 25000),
	S2MPB03_LDO_DESC(S2MPB03_LDO4, "LDO4", "s2mpb03-ldo4",
			 S2MPB03_REG_LDO4_CTRL, 700000, 12500),
	S2MPB03_LDO_DESC(S2MPB03_LDO5, "LDO5", "s2mpb03-ldo5",
			 S2MPB03_REG_LDO5_CTRL, 1800000, 25000),
	S2MPB03_LDO_DESC(S2MPB03_LDO6, "LDO6", "s2mpb03-ldo6",
			 S2MPB03_REG_LDO6_CTRL, 1800000, 25000),
	S2MPB03_LDO_DESC(S2MPB03_LDO7, "LDO7", "s2mpb03-ldo7",
			 S2MPB03_REG_LDO7_CTRL, 1800000, 25000),
};

static int s2mpb03_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct regulator_config cfg = {};
	struct regmap *regmap;
	unsigned int id = 0;
	int i, ret;

	regmap = devm_regmap_init_i2c(client, &s2mpb03_regmap_config);
	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	ret = regmap_read(regmap, S2MPB03_REG_PMIC_ID, &id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read S2MPB03 ID\n");

	cfg.dev = dev;
	cfg.regmap = regmap;

	for (i = 0; i < S2MPB03_NUM_LDOS; i++) {
		struct regulator_dev *rdev;

		rdev = devm_regulator_register(dev, &s2mpb03_ldo_descs[i], &cfg);
		if (IS_ERR(rdev))
			return dev_err_probe(dev, PTR_ERR(rdev),
					     "failed to register %s\n",
					     s2mpb03_ldo_descs[i].name);
	}

	dev_info(dev, "Samsung S2MPB03 camera sub-PMIC probed (id=0x%02x, 7 LDOs)\n",
		 id);
	return 0;
}

static const struct of_device_id s2mpb03_of_match[] = {
	{ .compatible = "samsung,s2mpb03pmic" },
	{ .compatible = "samsung,s2mpb03" },
	{ }
};
MODULE_DEVICE_TABLE(of, s2mpb03_of_match);

static struct i2c_driver s2mpb03_driver = {
	.driver = {
		.name = "s2mpb03-regulator",
		.of_match_table = s2mpb03_of_match,
	},
	.probe = s2mpb03_probe,
};
module_i2c_driver(s2mpb03_driver);

MODULE_DESCRIPTION("Samsung S2MPB03 7-LDO camera sub-PMIC driver (Galaxy A22)");
MODULE_LICENSE("GPL");
