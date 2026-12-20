// SPDX-License-Identifier: GPL-2.0-only
/*
 * Silicon Mitus SM5714 Charger power_supply driver for Samsung Galaxy A22.
 *
 * Exposes standard USB/charger power_supply properties (ONLINE, STATUS,
 * HEALTH, PRESENT, INPUT_CURRENT_LIMIT, CONSTANT_CHARGE_CURRENT,
 * CONSTANT_CHARGE_VOLTAGE) for mainline UPower and Android healthd.
 */

#include <linux/mfd/sm5714_a22.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/regmap.h>

struct sm5714_charger {
	struct sm5714_a22_dev *mfd;
	struct power_supply *psy;
};

static int sm5714_chg_get_online(struct sm5714_charger *chg, int *val)
{
	unsigned int st1 = 0;
	int ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS1, &st1);
	if (ret)
		return ret;

	*val = !!(st1 & SM5714_STATUS1_VBUSPOK);
	return 0;
}

static int sm5714_chg_get_status(struct sm5714_charger *chg, int *val)
{
	unsigned int st1 = 0, st2 = 0;
	int ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS1, &st1);
	if (ret)
		return ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS2, &st2);
	if (ret)
		return ret;

	if (!(st1 & SM5714_STATUS1_VBUSPOK))
		*val = POWER_SUPPLY_STATUS_DISCHARGING;
	else if (st2 & (SM5714_STATUS2_DONE | SM5714_STATUS2_TOPOFF))
		*val = POWER_SUPPLY_STATUS_FULL;
	else if (st2 & SM5714_STATUS2_CHGON)
		*val = POWER_SUPPLY_STATUS_CHARGING;
	else
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;

	return 0;
}

static int sm5714_chg_get_health(struct sm5714_charger *chg, int *val)
{
	unsigned int st1 = 0, st2 = 0;
	int ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS1, &st1);
	if (ret)
		return ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS2, &st2);
	if (ret)
		return ret;

	if (st1 & SM5714_STATUS1_VBUSOVP)
		*val = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
	else if (st2 & SM5714_STATUS2_BATOVP)
		*val = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
	else if (st2 & SM5714_STATUS2_NOBAT)
		*val = POWER_SUPPLY_HEALTH_DEAD;
	else
		*val = POWER_SUPPLY_HEALTH_GOOD;

	return 0;
}

static int sm5714_chg_get_icl(struct sm5714_charger *chg, int *val)
{
	unsigned int reg = 0;
	int ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_VBUSCNTL, &reg);
	if (ret)
		return ret;

	*val = (100 + (int)(reg & SM5714_VBUSCNTL_LIMIT_MASK) * 25) * 1000;
	return 0;
}

static int sm5714_chg_get_fcc(struct sm5714_charger *chg, int *val)
{
	unsigned int reg = 0;
	int ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_CHGCNTL2, &reg);
	if (ret)
		return ret;

	if (reg < 0x07)
		*val = 109375;
	else
		*val = 109375 + ((int)reg - 0x07) * 15625;

	return 0;
}

static int sm5714_chg_get_vfloat(struct sm5714_charger *chg, int *val)
{
	unsigned int reg = 0;
	int sel, ret;

	ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_CHGCNTL4, &reg);
	if (ret)
		return ret;

	sel = reg & SM5714_CHGCNTL4_BATREG_MASK;
	if (sel <= 3)
		*val = (3700 + sel * 50) * 1000;
	else if (sel <= 5)
		*val = (3900 + (sel - 4) * 100) * 1000;
	else
		*val = (4050 + (sel - 6) * 10) * 1000;

	return 0;
}

static int sm5714_chg_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct sm5714_charger *chg = power_supply_get_drvdata(psy);
	unsigned int st2 = 0;
	int ret;

	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
		return sm5714_chg_get_online(chg, &val->intval);
	case POWER_SUPPLY_PROP_STATUS:
		return sm5714_chg_get_status(chg, &val->intval);
	case POWER_SUPPLY_PROP_HEALTH:
		return sm5714_chg_get_health(chg, &val->intval);
	case POWER_SUPPLY_PROP_PRESENT:
		ret = regmap_read(chg->mfd->regmap, SM5714_CHG_REG_STATUS2, &st2);
		if (ret)
			return ret;
		val->intval = !(st2 & SM5714_STATUS2_NOBAT);
		return 0;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		return sm5714_chg_get_icl(chg, &val->intval);
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		return sm5714_chg_get_fcc(chg, &val->intval);
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		return sm5714_chg_get_vfloat(chg, &val->intval);
	case POWER_SUPPLY_PROP_USB_TYPE:
		val->intval = POWER_SUPPLY_USB_TYPE_SDP;
		return 0;
	default:
		return -EINVAL;
	}
}

static const enum power_supply_property sm5714_chg_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_USB_TYPE,
};

static const struct power_supply_desc sm5714_chg_desc = {
	.name = "usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP) |
		     BIT(POWER_SUPPLY_USB_TYPE_CDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_C) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD),
	.properties = sm5714_chg_props,
	.num_properties = ARRAY_SIZE(sm5714_chg_props),
	.get_property = sm5714_chg_get_property,
};

static int sm5714_charger_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sm5714_a22_dev *mfd = dev_get_drvdata(dev->parent);
	struct power_supply_config cfg = {};
	struct sm5714_charger *chg;

	if (!mfd || !mfd->regmap)
		return -ENODEV;

	chg = devm_kzalloc(dev, sizeof(*chg), GFP_KERNEL);
	if (!chg)
		return -ENOMEM;

	chg->mfd = mfd;
	cfg.drv_data = chg;
	cfg.fwnode = dev_fwnode(dev);

	chg->psy = devm_power_supply_register(dev, &sm5714_chg_desc, &cfg);
	if (IS_ERR(chg->psy))
		return dev_err_probe(dev, PTR_ERR(chg->psy),
				     "failed to register SM5714 charger supply\n");

	dev_info(dev, "SM5714 charger power_supply registered as 'usb'\n");
	return 0;
}

static struct platform_driver sm5714_charger_driver = {
	.driver = {
		.name = "sm5714-charger",
	},
	.probe = sm5714_charger_probe,
};
module_platform_driver(sm5714_charger_driver);

MODULE_DESCRIPTION("Silicon Mitus SM5714 charger driver (Galaxy A22)");
MODULE_LICENSE("GPL");
