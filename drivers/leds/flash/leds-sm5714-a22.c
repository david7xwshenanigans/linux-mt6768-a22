// SPDX-License-Identifier: GPL-2.0-only
/*
 * Silicon Mitus SM5714 Flash/Torch LED driver for Samsung Galaxy A22.
 *
 * Exposes standard Linux led_classdev_flash plus optional Samsung camera
 * HAL compatibility sysfs (/sys/class/camera/flash/rear_flash).
 */

#include <linux/a22_of_gpio.h>
#include <linux/device.h>
#include <linux/gpio/consumer.h>
#include <linux/led-class-flash.h>
#include <linux/mfd/sm5714_a22.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

struct sm5714_fled {
	struct device *dev;
	struct sm5714_a22_dev *mfd;
	struct led_classdev_flash fled_cdev;
	struct mutex lock;
	struct gpio_desc *flash_en;
	struct gpio_desc *torch_en;
	u32 flash_cur;
	u32 torch_cur;
	bool flash_on;
	bool torch_on;
	struct class *cam_class;
	struct device *flash_dev;
};

static struct sm5714_fled *to_sm5714_fled(struct led_classdev_flash *fc)
{
	return container_of(fc, struct sm5714_fled, fled_cdev);
}

static int sm5714_fled_set_mode(struct sm5714_fled *fled, u8 mode)
{
	struct regmap *rm = fled->mfd->regmap;
	int ret;

	if (mode == SM5714_FLED_MODE_FLASH || mode == SM5714_FLED_MODE_TORCH ||
	    mode == SM5714_FLED_MODE_EXTERNAL) {
		ret = regmap_update_bits(rm, SM5714_CHG_REG_BSTCNTL1,
					 SM5714_BSTCNTL1_BSTOUT_MASK,
					 SM5714_BSTCNTL1_BSTOUT_5P1V);
		if (ret)
			return ret;

		ret = regmap_update_bits(rm, SM5714_CHG_REG_CNTL2,
					 SM5714_CNTL2_OP_MODE_MASK,
					 SM5714_OP_MODE_FLASH_BOOST);
		if (ret)
			return ret;
	}

	ret = regmap_update_bits(rm, SM5714_CHG_REG_FLEDCNTL1,
				 SM5714_FLEDCNTL1_MODE_MASK, mode);
	if (ret)
		return ret;

	if (mode == SM5714_FLED_MODE_OFF)
		regmap_update_bits(rm, SM5714_CHG_REG_CNTL2,
				   SM5714_CNTL2_OP_MODE_MASK,
				   SM5714_OP_MODE_CHG_ON_VBUS);

	return 0;
}

static int sm5714_fled_update_currents(struct sm5714_fled *fled)
{
	u8 val = (fled->flash_cur & SM5714_FLEDCNTL2_FLASH_MASK) |
		 ((fled->torch_cur << 4) & SM5714_FLEDCNTL2_TORCH_MASK);

	return regmap_write(fled->mfd->regmap, SM5714_CHG_REG_FLEDCNTL2, val);
}

static int sm5714_fled_torch_set(struct led_classdev *cdev,
				 enum led_brightness brightness)
{
	struct led_classdev_flash *fc = lcdev_to_flcdev(cdev);
	struct sm5714_fled *fled = to_sm5714_fled(fc);
	int ret;

	guard(mutex)(&fled->lock);

	if (brightness == LED_OFF) {
		if (fled->torch_en)
			gpiod_set_value_cansleep(fled->torch_en, 0);
		fled->torch_on = false;
		if (!fled->flash_on)
			return sm5714_fled_set_mode(fled, SM5714_FLED_MODE_OFF);
		return 0;
	}

	fled->torch_cur = min_t(u32, brightness - 1, 7);
	ret = sm5714_fled_update_currents(fled);
	if (ret)
		return ret;

	ret = sm5714_fled_set_mode(fled, fled->torch_en ?
				   SM5714_FLED_MODE_EXTERNAL :
				   SM5714_FLED_MODE_TORCH);
	if (ret)
		return ret;

	if (fled->torch_en)
		gpiod_set_value_cansleep(fled->torch_en, 1);

	fled->torch_on = true;
	return 0;
}

static int sm5714_fled_strobe_set(struct led_classdev_flash *fc, bool state)
{
	struct sm5714_fled *fled = to_sm5714_fled(fc);
	int ret;

	guard(mutex)(&fled->lock);

	if (!state) {
		if (fled->flash_en)
			gpiod_set_value_cansleep(fled->flash_en, 0);
		fled->flash_on = false;
		if (!fled->torch_on)
			return sm5714_fled_set_mode(fled, SM5714_FLED_MODE_OFF);
		return 0;
	}

	ret = sm5714_fled_update_currents(fled);
	if (ret)
		return ret;

	ret = sm5714_fled_set_mode(fled, fled->flash_en ?
				   SM5714_FLED_MODE_EXTERNAL :
				   SM5714_FLED_MODE_FLASH);
	if (ret)
		return ret;

	if (fled->flash_en)
		gpiod_set_value_cansleep(fled->flash_en, 1);

	fled->flash_on = true;
	return 0;
}

static int sm5714_fled_strobe_get(struct led_classdev_flash *fc, bool *state)
{
	struct sm5714_fled *fled = to_sm5714_fled(fc);

	*state = fled->flash_on;
	return 0;
}

static int sm5714_fled_brightness_set(struct led_classdev_flash *fc,
				      u32 brightness)
{
	struct sm5714_fled *fled = to_sm5714_fled(fc);

	guard(mutex)(&fled->lock);
	fled->flash_cur = min_t(u32, brightness, 15);
	return sm5714_fled_update_currents(fled);
}

static const struct led_flash_ops sm5714_flash_ops = {
	.flash_brightness_set = sm5714_fled_brightness_set,
	.strobe_set = sm5714_fled_strobe_set,
	.strobe_get = sm5714_fled_strobe_get,
};

static ssize_t rear_flash_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct sm5714_fled *fled = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", fled->torch_on ? fled->torch_cur + 1 : 0);
}

static ssize_t rear_flash_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct sm5714_fled *fled = dev_get_drvdata(dev);
	unsigned int val = 0;
	int ret;

	ret = kstrtouint(buf, 0, &val);
	if (ret)
		return ret;

	if (val == 0)
		sm5714_fled_torch_set(&fled->fled_cdev.led_cdev, LED_OFF);
	else
		sm5714_fled_torch_set(&fled->fled_cdev.led_cdev,
				      min_t(u32, val, 8));

	return count;
}
static DEVICE_ATTR_RW(rear_flash);

static int sm5714_fled_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct sm5714_a22_dev *mfd = dev_get_drvdata(dev->parent);
	struct led_classdev *lcdev;
	struct sm5714_fled *fled;
	int ret;

	if (!mfd || !mfd->regmap)
		return -ENODEV;

	fled = devm_kzalloc(dev, sizeof(*fled), GFP_KERNEL);
	if (!fled)
		return -ENOMEM;

	fled->dev = dev;
	fled->mfd = mfd;
	fled->flash_cur = 0x0f;
	fled->torch_cur = 0x07;

	of_property_read_u32(np, "flash-brightness", &fled->flash_cur);
	of_property_read_u32(np, "torch-brightness", &fled->torch_cur);

	fled->flash_en = devm_a22_of_gpiod_get_optional(dev, "flash-en-gpio",
							GPIOD_OUT_LOW,
							"sm5714-flash-en");
	if (IS_ERR(fled->flash_en)) {
		if (PTR_ERR(fled->flash_en) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(dev, "could not get flash-en-gpio: %ld\n",
			 PTR_ERR(fled->flash_en));
		fled->flash_en = NULL;
	}

	fled->torch_en = devm_a22_of_gpiod_get_optional(dev, "torch-en-gpio",
							GPIOD_OUT_LOW,
							"sm5714-torch-en");
	if (IS_ERR(fled->torch_en)) {
		if (PTR_ERR(fled->torch_en) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(dev, "could not get torch-en-gpio: %ld\n",
			 PTR_ERR(fled->torch_en));
		fled->torch_en = NULL;
	}

	ret = devm_mutex_init(dev, &fled->lock);
	if (ret)
		return ret;

	lcdev = &fled->fled_cdev.led_cdev;
	lcdev->name = "white:flash";
	lcdev->max_brightness = 8;
	lcdev->brightness_set_blocking = sm5714_fled_torch_set;
	lcdev->flags |= LED_DEV_CAP_FLASH;

	fled->fled_cdev.ops = &sm5714_flash_ops;
	fled->fled_cdev.brightness.min = 0;
	fled->fled_cdev.brightness.max = 15;
	fled->fled_cdev.brightness.step = 1;
	fled->fled_cdev.brightness.val = fled->flash_cur;

	platform_set_drvdata(pdev, fled);
	sm5714_fled_set_mode(fled, SM5714_FLED_MODE_OFF);

	ret = devm_led_classdev_flash_register(dev, &fled->fled_cdev);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register flash LED\n");

	fled->cam_class = class_create("camera");
	if (!IS_ERR(fled->cam_class)) {
		fled->flash_dev = device_create(fled->cam_class, dev, 0, fled, "flash");
		if (!IS_ERR(fled->flash_dev))
			device_create_file(fled->flash_dev, &dev_attr_rear_flash);
	} else {
		fled->cam_class = NULL;
	}

	dev_info(dev, "SM5714 flash/torch LED registered (flash=%u torch=%u)\n",
		 fled->flash_cur, fled->torch_cur);
	return 0;
}

static void sm5714_fled_remove(struct platform_device *pdev)
{
	struct sm5714_fled *fled = platform_get_drvdata(pdev);

	if (fled->flash_dev && !IS_ERR(fled->flash_dev)) {
		device_remove_file(fled->flash_dev, &dev_attr_rear_flash);
		device_unregister(fled->flash_dev);
	}
	if (fled->cam_class)
		class_destroy(fled->cam_class);
}

static const struct of_device_id sm5714_fled_of_match[] = {
	{ .compatible = "siliconmitus,sm5714-fled" },
	{ }
};
MODULE_DEVICE_TABLE(of, sm5714_fled_of_match);

static struct platform_driver sm5714_fled_driver = {
	.driver = {
		.name = "sm5714-fled",
		.of_match_table = sm5714_fled_of_match,
	},
	.probe = sm5714_fled_probe,
	.remove = sm5714_fled_remove,
};
module_platform_driver(sm5714_fled_driver);

MODULE_DESCRIPTION("Silicon Mitus SM5714 Flash/Torch LED driver (Galaxy A22)");
MODULE_LICENSE("GPL");
