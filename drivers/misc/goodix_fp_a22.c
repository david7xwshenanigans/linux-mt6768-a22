// SPDX-License-Identifier: GPL-2.0-only
/*
 * Goodix GW36T1 secure fingerprint platform driver for Samsung Galaxy A22.
 *
 * SPI transfers execute inside TrustZone TEE on A22; this driver manages
 * power/reset/IRQ GPIOs, SPI clock gating, /dev/goodix_fp ioctls, netlink
 * route 25 notifications, and /sys/class/fingerprint/fingerprint sysfs.
 */

#include <linux/a22_of_gpio.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/netlink.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/skbuff.h>
#include <linux/uaccess.h>
#include <net/net_namespace.h>
#include <net/sock.h>

#define GF_NETLINK_ROUTE		25
#define GF_NETLINK_IRQ			1

#define GF_IOC_MAGIC			'g'
#define GF_IOC_INIT			_IOR(GF_IOC_MAGIC, 0, u8)
#define GF_IOC_EXIT			_IO(GF_IOC_MAGIC, 1)
#define GF_IOC_RESET			_IO(GF_IOC_MAGIC, 2)
#define GF_IOC_ENABLE_IRQ		_IO(GF_IOC_MAGIC, 3)
#define GF_IOC_DISABLE_IRQ		_IO(GF_IOC_MAGIC, 4)
#define GF_IOC_ENABLE_SPI_CLK		_IOW(GF_IOC_MAGIC, 5, u32)
#define GF_IOC_DISABLE_SPI_CLK		_IO(GF_IOC_MAGIC, 6)
#define GF_IOC_ENABLE_POWER		_IO(GF_IOC_MAGIC, 7)
#define GF_IOC_DISABLE_POWER		_IO(GF_IOC_MAGIC, 8)
#define GF_IOC_GET_FW_INFO		_IOR(GF_IOC_MAGIC, 11, u8)
#define GF_IOC_SET_SENSOR_TYPE		_IOW(GF_IOC_MAGIC, 18, u32)
#define GF_IOC_POWER_CONTROL		_IOW(GF_IOC_MAGIC, 19, u32)
#define GF_IOC_SPEEDUP			_IOW(GF_IOC_MAGIC, 20, u32)
#define GF_IOC_GET_ORIENT		_IOR(GF_IOC_MAGIC, 22, u32)

struct gf_a22_dev {
	struct device *dev;
	struct miscdevice miscdev;
	struct gpio_desc *pwr_gpio;
	struct gpio_desc *rst_gpio;
	struct gpio_desc *irq_gpio;
	struct clk *spi_clk;
	struct sock *nl_sk;
	struct mutex lock;
	int irq;
	u32 nl_pid;
	u32 orient;
	bool irq_enabled;
	bool pwr_on;
	bool clk_on;
	const char *chip_id;
	struct class *fp_class;
	struct device *fp_dev;
};

static struct gf_a22_dev *g_gf_dev;

static void gf_set_irq(struct gf_a22_dev *gf, bool on)
{
	if (gf->irq <= 0 || gf->irq_enabled == on)
		return;

	if (on)
		enable_irq(gf->irq);
	else
		disable_irq_nosync(gf->irq);
	gf->irq_enabled = on;
}

static void gf_set_power(struct gf_a22_dev *gf, bool on)
{
	if (!gf->pwr_gpio || gf->pwr_on == on)
		return;

	gpiod_set_value_cansleep(gf->pwr_gpio, on ? 1 : 0);
	gf->pwr_on = on;
	msleep(on ? 10 : 5);
}

static void gf_hw_reset(struct gf_a22_dev *gf)
{
	if (!gf->rst_gpio)
		return;

	gpiod_set_value_cansleep(gf->rst_gpio, 0);
	usleep_range(3000, 4000);
	gpiod_set_value_cansleep(gf->rst_gpio, 1);
	usleep_range(3000, 4000);
}

static void gf_nl_recv(struct sk_buff *skb)
{
	struct nlmsghdr *nlh;

	if (!g_gf_dev || !skb)
		return;

	nlh = nlmsg_hdr(skb);
	if (nlh && nlh->nlmsg_pid)
		WRITE_ONCE(g_gf_dev->nl_pid, nlh->nlmsg_pid);
}

static void gf_nl_send(struct gf_a22_dev *gf, u8 cmd)
{
	struct sk_buff *skb;
	struct nlmsghdr *nlh;
	u32 pid = READ_ONCE(gf->nl_pid);

	if (!gf->nl_sk || !pid)
		return;

	skb = nlmsg_new(sizeof(cmd), GFP_KERNEL);
	if (!skb)
		return;

	nlh = nlmsg_put(skb, 0, 0, NLMSG_DONE, sizeof(cmd), 0);
	if (!nlh) {
		kfree_skb(skb);
		return;
	}

	*(u8 *)nlmsg_data(nlh) = cmd;
	NETLINK_CB(skb).dst_group = 0;
	nlmsg_unicast(gf->nl_sk, skb, pid);
}

static irqreturn_t gf_irq_handler(int irq, void *data)
{
	struct gf_a22_dev *gf = data;

	gf_nl_send(gf, GF_NETLINK_IRQ);
	return IRQ_HANDLED;
}

static long gf_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct gf_a22_dev *gf = container_of(filp->private_data,
					     struct gf_a22_dev, miscdev);
	u8 val8;
	u32 val32;

	guard(mutex)(&gf->lock);

	switch (cmd) {
	case GF_IOC_INIT:
		val8 = GF_NETLINK_ROUTE;
		if (copy_to_user((void __user *)arg, &val8, sizeof(val8)))
			return -EFAULT;
		return 0;
	case GF_IOC_EXIT:
		WRITE_ONCE(gf->nl_pid, 0);
		return 0;
	case GF_IOC_RESET:
		gf_hw_reset(gf);
		return 0;
	case GF_IOC_ENABLE_IRQ:
		gf_set_irq(gf, true);
		return 0;
	case GF_IOC_DISABLE_IRQ:
		gf_set_irq(gf, false);
		return 0;
	case GF_IOC_ENABLE_SPI_CLK:
		if (gf->spi_clk && !gf->clk_on) {
			if (!clk_prepare_enable(gf->spi_clk))
				gf->clk_on = true;
		}
		return 0;
	case GF_IOC_DISABLE_SPI_CLK:
		if (gf->spi_clk && gf->clk_on) {
			clk_disable_unprepare(gf->spi_clk);
			gf->clk_on = false;
		}
		return 0;
	case GF_IOC_ENABLE_POWER:
		gf_set_power(gf, true);
		return 0;
	case GF_IOC_DISABLE_POWER:
		gf_set_power(gf, false);
		return 0;
	case GF_IOC_POWER_CONTROL:
		if (copy_from_user(&val32, (void __user *)arg, sizeof(val32)))
			return -EFAULT;
		gf_set_power(gf, !!val32);
		return 0;
	case GF_IOC_GET_FW_INFO:
		val8 = 1;
		if (copy_to_user((void __user *)arg, &val8, sizeof(val8)))
			return -EFAULT;
		return 0;
	case GF_IOC_SET_SENSOR_TYPE:
	case GF_IOC_SPEEDUP:
		return 0;
	case GF_IOC_GET_ORIENT:
		val32 = gf->orient;
		if (copy_to_user((void __user *)arg, &val32, sizeof(val32)))
			return -EFAULT;
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations gf_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = gf_ioctl,
	.compat_ioctl = gf_ioctl,
};

static ssize_t adm_show(struct device *dev, struct device_attribute *attr,
			char *buf)
{
	return sysfs_emit(buf, "1\n");
}
static DEVICE_ATTR_RO(adm);

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct gf_a22_dev *gf = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", gf->chip_id);
}
static DEVICE_ATTR_RO(name);

static ssize_t vendor_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	return sysfs_emit(buf, "GOODIX\n");
}
static DEVICE_ATTR_RO(vendor);

static ssize_t type_check_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "2\n");
}
static DEVICE_ATTR_RO(type_check);

static struct attribute *gf_fp_attrs[] = {
	&dev_attr_adm.attr,
	&dev_attr_name.attr,
	&dev_attr_vendor.attr,
	&dev_attr_type_check.attr,
	NULL,
};
ATTRIBUTE_GROUPS(gf_fp);

static int gf_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct netlink_kernel_cfg cfg = { .input = gf_nl_recv };
	struct gf_a22_dev *gf;
	int ret;

	gf = devm_kzalloc(dev, sizeof(*gf), GFP_KERNEL);
	if (!gf)
		return -ENOMEM;

	gf->dev = dev;
	gf->chip_id = "GW36T1";
	of_property_read_string(np, "goodix,chip_id", &gf->chip_id);
	of_property_read_u32(np, "goodix,orient", &gf->orient);

	gf->pwr_gpio = devm_a22_of_gpiod_get_optional(dev, "goodix,gpio_pwr",
						      GPIOD_OUT_LOW, "gw3x-pwr");
	if (IS_ERR(gf->pwr_gpio)) {
		if (PTR_ERR(gf->pwr_gpio) == -EBUSY) {
			dev_warn(dev, "power GPIO busy (held by DTBO fixed regulator); continuing without direct GPIO\n");
			gf->pwr_gpio = NULL;
		} else {
			return PTR_ERR(gf->pwr_gpio);
		}
	}

	gf->rst_gpio = devm_a22_of_gpiod_get_optional(dev, "goodix,gpio_reset",
						      GPIOD_OUT_LOW, "gw3x-rst");
	if (IS_ERR(gf->rst_gpio)) {
		if (PTR_ERR(gf->rst_gpio) == -EBUSY) {
			dev_warn(dev, "reset GPIO busy (held by DTBO pinctrl); continuing without direct GPIO\n");
			gf->rst_gpio = NULL;
		} else {
			return PTR_ERR(gf->rst_gpio);
		}
	}

	gf->irq_gpio = devm_a22_of_gpiod_get_optional(dev, "goodix,gpio_irq",
						      GPIOD_IN, "gw3x-irq");
	if (IS_ERR(gf->irq_gpio)) {
		if (PTR_ERR(gf->irq_gpio) == -EBUSY) {
			dev_warn(dev, "IRQ GPIO busy; continuing without direct IRQ\n");
			gf->irq_gpio = NULL;
		} else {
			return PTR_ERR(gf->irq_gpio);
		}
	}

	gf->spi_clk = devm_clk_get_optional(dev, "spi-clk");
	if (IS_ERR(gf->spi_clk))
		gf->spi_clk = NULL;

	ret = devm_mutex_init(dev, &gf->lock);
	if (ret)
		return ret;

	g_gf_dev = gf;
	gf->nl_sk = netlink_kernel_create(&init_net, GF_NETLINK_ROUTE, &cfg);
	if (!gf->nl_sk)
		dev_warn(dev, "failed to create netlink route %d\n",
			 GF_NETLINK_ROUTE);

	gf->irq = gf->irq_gpio ? gpiod_to_irq(gf->irq_gpio) : -EINVAL;
	if (gf->irq > 0) {
		gf->irq_enabled = true;
		ret = devm_request_threaded_irq(dev, gf->irq, NULL,
						gf_irq_handler,
						IRQF_TRIGGER_RISING | IRQF_ONESHOT,
						"goodix_fp", gf);
		if (ret)
			dev_warn(dev, "failed to request IRQ %d: %d\n",
				 gf->irq, ret);
		else
			gf_set_irq(gf, false);
	}

	gf->miscdev.minor = MISC_DYNAMIC_MINOR;
	gf->miscdev.name = "goodix_fp";
	gf->miscdev.fops = &gf_fops;
	ret = misc_register(&gf->miscdev);
	if (ret)
		goto err_nl;

	gf->fp_class = class_create("fingerprint");
	if (!IS_ERR(gf->fp_class)) {
		gf->fp_dev = device_create_with_groups(gf->fp_class, dev, 0, gf,
						       gf_fp_groups,
						       "fingerprint");
		if (IS_ERR(gf->fp_dev))
			gf->fp_dev = NULL;
	} else {
		gf->fp_class = NULL;
	}

	platform_set_drvdata(pdev, gf);
	dev_info(dev, "Goodix %s fingerprint platform ready at /dev/goodix_fp\n",
		 gf->chip_id);
	return 0;

err_nl:
	if (gf->nl_sk)
		netlink_kernel_release(gf->nl_sk);
	g_gf_dev = NULL;
	return ret;
}

static void gf_remove(struct platform_device *pdev)
{
	struct gf_a22_dev *gf = platform_get_drvdata(pdev);

	if (gf->fp_dev)
		device_unregister(gf->fp_dev);
	if (gf->fp_class)
		class_destroy(gf->fp_class);
	misc_deregister(&gf->miscdev);
	if (gf->nl_sk)
		netlink_kernel_release(gf->nl_sk);
	if (gf->clk_on && gf->spi_clk)
		clk_disable_unprepare(gf->spi_clk);
	gf_set_power(gf, false);
	g_gf_dev = NULL;
}

static const struct of_device_id gf_of_match[] = {
	{ .compatible = "goodix,fingerprint" },
	{ }
};
MODULE_DEVICE_TABLE(of, gf_of_match);

static struct platform_driver gf_driver = {
	.driver = {
		.name = "goodix-fp-a22",
		.of_match_table = gf_of_match,
	},
	.probe = gf_probe,
	.remove = gf_remove,
};
module_platform_driver(gf_driver);

MODULE_DESCRIPTION("Goodix GW36T1 secure fingerprint driver (Galaxy A22)");
MODULE_LICENSE("GPL");
