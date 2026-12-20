// SPDX-License-Identifier: GPL-2.0-only
/*
 * Imagis ISG5320A SAR grip sensor driver for Samsung Galaxy A22.
 *
 * Handles both main (i2c31 @ 0x2c, irq GPIO17) and sub (i2c5 @ 0x28, irq GPIO19)
 * sensors, parses the DT calibration table ("<prefix>,set_reg"), reports EV_REL
 * events on Linux input, and exposes /sys/class/sensors/grip_sensor{,_sub}.
 */

#include <linux/a22_of_gpio.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/slab.h>

#define ISG5320A_REG_IRQSRC		0x00
#define ISG5320A_REG_IRQSTS		0x01
#define ISG5320A_REG_IRQFUNC		0x07
#define ISG5320A_REG_CDC16_T_H		0x5a
#define ISG5320A_REG_BSL16_B_H		0x5c
#define ISG5320A_REG_B_PROXCTL3		0x9b
#define ISG5320A_REG_PROTECT		0xcd
#define ISG5320A_REG_SOFTRESET		0xfd
#define ISG5320A_REG_CHIPID		0xfe

#define ISG5320A_PROX_STATE		BIT(4)
#define ISG5320A_IRQFUNC_EN		0x0d
#define ISG5320A_IRQFUNC_DIS		0x13

struct isg5320a_data {
	struct i2c_client *client;
	struct regmap *regmap;
	struct input_dev *input;
	struct gpio_desc *irq_gpio;
	struct mutex lock;
	bool is_sub;
	bool enabled;
	int irq;
	u8 chip_id;
	struct device *sensor_dev;
};

static DEFINE_MUTEX(isg_class_lock);
static struct class *isg_sensors_class;
static int isg_class_refcnt;

static const struct regmap_config isg5320a_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xff,
	.cache_type = REGCACHE_NONE,
};

static int isg5320a_apply_dt_table(struct isg5320a_data *d)
{
	const char *prop = d->is_sub ? "isg5320a_sub,set_reg" : "isg5320a,set_reg";
	struct device_node *np = d->client->dev.of_node;
	int nbytes, i;
	u8 *buf;

	nbytes = of_property_count_u8_elems(np, prop);
	if (nbytes <= 0 || (nbytes % 2) != 0)
		return 0;

	buf = kmalloc(nbytes, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	if (of_property_read_u8_array(np, prop, buf, nbytes)) {
		kfree(buf);
		return -EINVAL;
	}

	for (i = 0; i < nbytes; i += 2)
		regmap_write(d->regmap, buf[i], buf[i + 1]);

	kfree(buf);
	return 0;
}

static irqreturn_t isg5320a_irq_handler(int irq, void *data)
{
	struct isg5320a_data *d = data;
	unsigned int src = 0, sts = 0;

	guard(mutex)(&d->lock);

	regmap_read(d->regmap, ISG5320A_REG_IRQSRC, &src);
	if (regmap_read(d->regmap, ISG5320A_REG_IRQSTS, &sts))
		return IRQ_HANDLED;

	input_report_rel(d->input, REL_MISC,
			 (sts & ISG5320A_PROX_STATE) ? 1 : 2);
	input_sync(d->input);
	return IRQ_HANDLED;
}

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "ISG5320A\n");
}
static DEVICE_ATTR_RO(name);

static ssize_t vendor_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	return sysfs_emit(buf, "IMAGIS\n");
}
static DEVICE_ATTR_RO(vendor);

static ssize_t raw_data_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct isg5320a_data *d = dev_get_drvdata(dev);
	unsigned int h = 0, l = 0;

	regmap_read(d->regmap, ISG5320A_REG_CDC16_T_H, &h);
	regmap_read(d->regmap, ISG5320A_REG_CDC16_T_H + 1, &l);
	return sysfs_emit(buf, "%u\n", (h << 8) | l);
}
static DEVICE_ATTR_RO(raw_data);

static ssize_t threshold_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	struct isg5320a_data *d = dev_get_drvdata(dev);
	unsigned int h = 0, l = 0;

	regmap_read(d->regmap, ISG5320A_REG_B_PROXCTL3, &h);
	regmap_read(d->regmap, ISG5320A_REG_B_PROXCTL3 + 1, &l);
	return sysfs_emit(buf, "%u\n", (h << 8) | l);
}
static DEVICE_ATTR_RO(threshold);

static ssize_t ch_state_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct isg5320a_data *d = dev_get_drvdata(dev);
	unsigned int sts = 0;

	regmap_read(d->regmap, ISG5320A_REG_IRQSTS, &sts);
	return sysfs_emit(buf, "%d\n", (sts & ISG5320A_PROX_STATE) ? 1 : 0);
}
static DEVICE_ATTR_RO(ch_state);

static struct attribute *isg5320a_attrs[] = {
	&dev_attr_name.attr,
	&dev_attr_vendor.attr,
	&dev_attr_raw_data.attr,
	&dev_attr_threshold.attr,
	&dev_attr_ch_state.attr,
	NULL,
};
ATTRIBUTE_GROUPS(isg5320a);

static int isg5320a_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct isg5320a_data *d;
	unsigned int dummy = 0, id = 0;
	const char *prop_irq;
	int ret;

	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	d->client = client;
	d->is_sub = of_device_is_compatible(dev->of_node, "isg5320a_sub");
	d->regmap = devm_regmap_init_i2c(client, &isg5320a_regmap_config);
	if (IS_ERR(d->regmap))
		return PTR_ERR(d->regmap);

	ret = regmap_read(d->regmap, ISG5320A_REG_IRQSRC, &dummy);
	if (ret)
		return dev_err_probe(dev, ret, "ISG5320A not responding\n");

	/* Soft reset and apply calibration table from DT */
	regmap_write(d->regmap, ISG5320A_REG_PROTECT, 0xde);
	regmap_write(d->regmap, ISG5320A_REG_SOFTRESET, 0xde);
	msleep(20);
	regmap_read(d->regmap, ISG5320A_REG_CHIPID, &id);
	d->chip_id = id & 0xff;

	isg5320a_apply_dt_table(d);
	regmap_write(d->regmap, ISG5320A_REG_IRQFUNC, ISG5320A_IRQFUNC_EN);
	d->enabled = true;

	ret = devm_mutex_init(dev, &d->lock);
	if (ret)
		return ret;

	d->input = devm_input_allocate_device(dev);
	if (!d->input)
		return -ENOMEM;

	d->input->name = d->is_sub ? "grip_sensor_sub" : "grip_sensor";
	d->input->id.bustype = BUS_I2C;
	d->input->dev.parent = dev;
	__set_bit(EV_REL, d->input->evbit);
	__set_bit(REL_MISC, d->input->relbit);
	__set_bit(REL_X, d->input->relbit);

	ret = input_register_device(d->input);
	if (ret)
		return ret;

	prop_irq = d->is_sub ? "isg5320a_sub,irq-gpio" : "isg5320a,irq-gpio";
	d->irq_gpio = devm_a22_of_gpiod_get_optional(dev, prop_irq, GPIOD_IN,
						     d->input->name);
	if (IS_ERR(d->irq_gpio))
		d->irq_gpio = NULL;

	d->irq = d->irq_gpio ? gpiod_to_irq(d->irq_gpio) : client->irq;
	if (d->irq > 0) {
		ret = devm_request_threaded_irq(dev, d->irq, NULL,
						isg5320a_irq_handler,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
						d->input->name, d);
		if (ret)
			dev_warn(dev, "failed to request IRQ %d: %d\n",
				 d->irq, ret);
	}

	mutex_lock(&isg_class_lock);
	if (!isg_sensors_class) {
		isg_sensors_class = class_create("sensors");
		if (IS_ERR(isg_sensors_class))
			isg_sensors_class = NULL;
	}
	if (isg_sensors_class) {
		isg_class_refcnt++;
		d->sensor_dev = device_create_with_groups(isg_sensors_class, dev,
							  0, d, isg5320a_groups,
							  "%s", d->input->name);
		if (IS_ERR(d->sensor_dev))
			d->sensor_dev = NULL;
	}
	mutex_unlock(&isg_class_lock);

	i2c_set_clientdata(client, d);
	dev_info(dev, "%s probed (chip_id=0x%02x, irq=%d)\n",
		 d->input->name, d->chip_id, d->irq);
	return 0;
}

static void isg5320a_remove(struct i2c_client *client)
{
	struct isg5320a_data *d = i2c_get_clientdata(client);

	regmap_write(d->regmap, ISG5320A_REG_IRQFUNC, ISG5320A_IRQFUNC_DIS);
	mutex_lock(&isg_class_lock);
	if (d->sensor_dev)
		device_unregister(d->sensor_dev);
	if (isg_class_refcnt > 0 && --isg_class_refcnt == 0 &&
	    isg_sensors_class) {
		class_destroy(isg_sensors_class);
		isg_sensors_class = NULL;
	}
	mutex_unlock(&isg_class_lock);
}

static const struct of_device_id isg5320a_of_match[] = {
	{ .compatible = "isg5320a" },
	{ .compatible = "isg5320a_sub" },
	{ }
};
MODULE_DEVICE_TABLE(of, isg5320a_of_match);

static struct i2c_driver isg5320a_driver = {
	.driver = {
		.name = "isg5320a-a22",
		.of_match_table = isg5320a_of_match,
	},
	.probe = isg5320a_probe,
	.remove = isg5320a_remove,
};
module_i2c_driver(isg5320a_driver);

MODULE_DESCRIPTION("Imagis ISG5320A SAR grip sensor driver (Galaxy A22)");
MODULE_LICENSE("GPL");
