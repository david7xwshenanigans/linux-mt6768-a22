// SPDX-License-Identifier: GPL-2.0-only
/*
 * Android vibrator sysfs compatibility bridge for Samsung Galaxy A22.
 *
 * Exposes both /sys/class/leds/vibrator/{activate,duration,state,intensity,motor_type}
 * and /sys/class/timed_output/vibrator/{enable,motor_type} expected by
 * vendor.samsung.hardware.vibrator-service, driving mt6358_vibr_reg (3.3V)
 * safely from a workqueue scheduled by an hrtimer.
 */

#include <linux/device.h>
#include <linux/hrtimer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>

#define A22_VIB_MAX_MS	10000

struct a22_vib {
	struct device *dev;
	struct regulator *vdd;
	struct hrtimer timer;
	struct work_struct work;
	struct mutex lock;
	bool want_on;
	bool is_on;
	u32 duration_ms;
	u32 intensity;
	struct class *leds_class;
	struct device *led_dev;
	struct class *timed_class;
	struct device *timed_dev;
};

static void a22_vib_work_fn(struct work_struct *work)
{
	struct a22_vib *vib = container_of(work, struct a22_vib, work);
	bool on;

	guard(mutex)(&vib->lock);
	on = READ_ONCE(vib->want_on);
	if (on == vib->is_on)
		return;

	if (on) {
		if (!regulator_enable(vib->vdd))
			vib->is_on = true;
	} else {
		regulator_disable(vib->vdd);
		vib->is_on = false;
	}
}

static enum hrtimer_restart a22_vib_timer_fn(struct hrtimer *timer)
{
	struct a22_vib *vib = container_of(timer, struct a22_vib, timer);

	WRITE_ONCE(vib->want_on, false);
	schedule_work(&vib->work);
	return HRTIMER_NORESTART;
}

static void a22_vib_set_ms(struct a22_vib *vib, u32 ms)
{
	hrtimer_cancel(&vib->timer);
	ms = min_t(u32, ms, A22_VIB_MAX_MS);

	if (ms == 0) {
		WRITE_ONCE(vib->want_on, false);
		schedule_work(&vib->work);
		return;
	}

	WRITE_ONCE(vib->want_on, true);
	schedule_work(&vib->work);
	hrtimer_start(&vib->timer, ms_to_ktime(ms), HRTIMER_MODE_REL);
}

static ssize_t enable_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct a22_vib *vib = dev_get_drvdata(dev);
	ktime_t rem = hrtimer_get_remaining(&vib->timer);

	return sysfs_emit(buf, "%lld\n",
			  ktime_to_ms(rem) > 0 ? ktime_to_ms(rem) : 0LL);
}

static ssize_t enable_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct a22_vib *vib = dev_get_drvdata(dev);
	unsigned int ms = 0;

	if (kstrtouint(buf, 0, &ms))
		return -EINVAL;

	a22_vib_set_ms(vib, ms);
	return count;
}
static DEVICE_ATTR_RW(enable);

static ssize_t duration_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct a22_vib *vib = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", vib->duration_ms);
}

static ssize_t duration_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct a22_vib *vib = dev_get_drvdata(dev);
	unsigned int ms = 0;

	if (kstrtouint(buf, 0, &ms))
		return -EINVAL;

	vib->duration_ms = min_t(u32, ms, A22_VIB_MAX_MS);
	return count;
}
static DEVICE_ATTR_RW(duration);

static ssize_t activate_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct a22_vib *vib = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(vib->want_on) ? 1 : 0);
}

static ssize_t activate_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct a22_vib *vib = dev_get_drvdata(dev);
	unsigned int val = 0;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;

	a22_vib_set_ms(vib, val ? vib->duration_ms : 0);
	return count;
}
static DEVICE_ATTR_RW(activate);

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct a22_vib *vib = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(vib->want_on) ? 1 : 0);
}

static ssize_t state_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	return count;
}
static DEVICE_ATTR_RW(state);

static ssize_t intensity_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	struct a22_vib *vib = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", vib->intensity);
}

static ssize_t intensity_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct a22_vib *vib = dev_get_drvdata(dev);
	unsigned int val = 0;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;

	vib->intensity = val;
	return count;
}
static DEVICE_ATTR_RW(intensity);

static ssize_t motor_type_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "COINDC\n");
}
static DEVICE_ATTR_RO(motor_type);

static struct attribute *a22_vib_led_attrs[] = {
	&dev_attr_activate.attr,
	&dev_attr_duration.attr,
	&dev_attr_state.attr,
	&dev_attr_intensity.attr,
	&dev_attr_motor_type.attr,
	NULL,
};
ATTRIBUTE_GROUPS(a22_vib_led);

static struct attribute *a22_vib_timed_attrs[] = {
	&dev_attr_enable.attr,
	&dev_attr_motor_type.attr,
	NULL,
};
ATTRIBUTE_GROUPS(a22_vib_timed);

static struct regulator *a22_vib_get_supply(struct device *dev)
{
	struct device_node *sup_np, *haptic_np;
	struct regulator *reg;

	sup_np = of_parse_phandle(dev->of_node, "dc_vib-supply", 0);
	if (sup_np && of_device_is_available(sup_np)) {
		of_node_put(sup_np);
		return devm_regulator_get_optional(dev, "dc_vib");
	}
	of_node_put(sup_np);

	reg = devm_regulator_get_optional(dev, "vdd");
	if (!IS_ERR(reg) || PTR_ERR(reg) != -ENODEV)
		return reg;

	/*
	 * Stock DTBO dc_vib-supply targets disabled ldo-vibr-stub; share the
	 * real mt6358_vibr_reg referenced by mainline /vibrator with proper
	 * -EPROBE_DEFER handling until mt6358-regulator probes.
	 */
	haptic_np = of_find_compatible_node(NULL, NULL, "regulator-haptic");
	if (!haptic_np)
		return ERR_PTR(-ENODEV);

	reg = devm_of_regulator_get_optional(dev, haptic_np, "haptic");
	of_node_put(haptic_np);
	return reg;
}

static int a22_vib_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct a22_vib *vib;
	int ret;

	vib = devm_kzalloc(dev, sizeof(*vib), GFP_KERNEL);
	if (!vib)
		return -ENOMEM;

	vib->dev = dev;
	vib->intensity = 10000;
	vib->vdd = a22_vib_get_supply(dev);
	if (IS_ERR(vib->vdd))
		return dev_err_probe(dev, PTR_ERR(vib->vdd),
				     "failed to get vibrator supply\n");

	ret = devm_mutex_init(dev, &vib->lock);
	if (ret)
		return ret;

	INIT_WORK(&vib->work, a22_vib_work_fn);
	hrtimer_setup(&vib->timer, a22_vib_timer_fn, CLOCK_MONOTONIC,
		      HRTIMER_MODE_REL);

	platform_set_drvdata(pdev, vib);

	vib->timed_class = class_create("timed_output");
	if (!IS_ERR(vib->timed_class)) {
		vib->timed_dev = device_create_with_groups(vib->timed_class, dev,
							   0, vib,
							   a22_vib_timed_groups,
							   "vibrator");
		if (IS_ERR(vib->timed_dev))
			vib->timed_dev = NULL;
	} else {
		vib->timed_class = NULL;
	}

	/* Also expose /sys/class/leds/vibrator if leds class isn't already bound */
	vib->leds_class = class_create("vibrator_compat");
	if (!IS_ERR(vib->leds_class)) {
		vib->led_dev = device_create_with_groups(vib->leds_class, dev,
							 0, vib,
							 a22_vib_led_groups,
							 "vibrator");
		if (IS_ERR(vib->led_dev))
			vib->led_dev = NULL;
	} else {
		vib->leds_class = NULL;
	}

	dev_info(dev, "A22 vibrator Android compat bridge ready (COINDC)\n");
	return 0;
}

static void a22_vib_remove(struct platform_device *pdev)
{
	struct a22_vib *vib = platform_get_drvdata(pdev);

	hrtimer_cancel(&vib->timer);
	cancel_work_sync(&vib->work);

	if (vib->is_on)
		regulator_disable(vib->vdd);
	if (vib->led_dev)
		device_unregister(vib->led_dev);
	if (vib->leds_class)
		class_destroy(vib->leds_class);
	if (vib->timed_dev)
		device_unregister(vib->timed_dev);
	if (vib->timed_class)
		class_destroy(vib->timed_class);
}

static const struct of_device_id a22_vib_of_match[] = {
	{ .compatible = "samsung,dc_vibrator" },
	{ .compatible = "a22,vibrator-compat" },
	{ }
};
MODULE_DEVICE_TABLE(of, a22_vib_of_match);

static struct platform_driver a22_vib_driver = {
	.driver = {
		.name = "a22-vib-compat",
		.of_match_table = a22_vib_of_match,
	},
	.probe = a22_vib_probe,
	.remove = a22_vib_remove,
};
module_platform_driver(a22_vib_driver);

MODULE_DESCRIPTION("Samsung Galaxy A22 vibrator Android compatibility bridge");
MODULE_LICENSE("GPL");
