// SPDX-License-Identifier: GPL-2.0-only
/*
 * NXP PN547 / SN100U NFC character device driver for Samsung Galaxy A22.
 *
 * Exposes /dev/pn547 with PN547_SET_PWR ioctl and /sys/class/nfc_sec/{pvdd,nfc_support}
 * matching stock Android nxp.android.hardware.nfc@1.2-service and libsec-ril.
 */

#include <linux/a22_of_gpio.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/poll.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define PN547_MAGIC		0xe9
#define PN547_SET_PWR		_IOW(PN547_MAGIC, 0x01, unsigned long)
#define PN547_MAX_BUFFER	512

struct pn547_dev {
	struct i2c_client *client;
	struct miscdevice miscdev;
	struct mutex read_mutex;
	struct mutex pwr_mutex;
	wait_queue_head_t read_wq;
	struct gpio_desc *irq_gpio;
	struct gpio_desc *ven_gpio;
	struct gpio_desc *firm_gpio;
	struct gpio_desc *clk_req_gpio;
	struct gpio_desc *det_gpio;
	struct regulator *pvdd;
	int irq;
	bool irq_enabled;
	bool pvdd_on;
	bool cancel_read;
	u8 *kbuf;
	struct class *nfc_class;
	struct device *nfc_dev;
};

static void pn547_enable_irq(struct pn547_dev *dev, bool en)
{
	if (dev->irq <= 0 || dev->irq_enabled == en)
		return;

	if (en)
		enable_irq(dev->irq);
	else
		disable_irq_nosync(dev->irq);
	dev->irq_enabled = en;
}

static irqreturn_t pn547_irq_handler(int irq, void *data)
{
	struct pn547_dev *dev = data;

	if (!dev->irq_gpio || gpiod_get_value_cansleep(dev->irq_gpio)) {
		pn547_enable_irq(dev, false);
		wake_up(&dev->read_wq);
	}
	return IRQ_HANDLED;
}

static int pn547_set_pvdd(struct pn547_dev *dev, bool on)
{
	int ret = 0;

	if (!dev->pvdd || dev->pvdd_on == on)
		return 0;

	if (on) {
		ret = regulator_enable(dev->pvdd);
		if (!ret) {
			dev->pvdd_on = true;
			msleep(10);
		}
	} else {
		ret = regulator_disable(dev->pvdd);
		if (!ret)
			dev->pvdd_on = false;
	}
	return ret;
}

static ssize_t pn547_read(struct file *filp, char __user *buf, size_t count,
			  loff_t *offset)
{
	struct pn547_dev *dev = container_of(filp->private_data,
					     struct pn547_dev, miscdev);
	int ret;

	if (count > PN547_MAX_BUFFER)
		count = PN547_MAX_BUFFER;

	guard(mutex)(&dev->read_mutex);

	if (dev->irq_gpio && !gpiod_get_value_cansleep(dev->irq_gpio)) {
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		dev->cancel_read = false;
		pn547_enable_irq(dev, true);
		ret = wait_event_interruptible(dev->read_wq,
					       gpiod_get_value_cansleep(dev->irq_gpio) ||
					       dev->cancel_read);
		pn547_enable_irq(dev, false);
		if (ret)
			return ret;
		if (dev->cancel_read)
			return -EINTR;
	}

	ret = i2c_master_recv(dev->client, dev->kbuf, count);
	if (ret < 0)
		return ret;
	if (ret > count)
		return -EIO;
	if (copy_to_user(buf, dev->kbuf, ret))
		return -EFAULT;

	return ret;
}

static ssize_t pn547_write(struct file *filp, const char __user *buf,
			   size_t count, loff_t *offset)
{
	struct pn547_dev *dev = container_of(filp->private_data,
					     struct pn547_dev, miscdev);

	if (count > PN547_MAX_BUFFER)
		count = PN547_MAX_BUFFER;

	if (copy_from_user(dev->kbuf, buf, count))
		return -EFAULT;

	return i2c_master_send(dev->client, dev->kbuf, count);
}

static __poll_t pn547_poll(struct file *filp, poll_table *wait)
{
	struct pn547_dev *dev = container_of(filp->private_data,
					     struct pn547_dev, miscdev);
	__poll_t mask = 0;

	poll_wait(filp, &dev->read_wq, wait);
	if (dev->irq_gpio && gpiod_get_value_cansleep(dev->irq_gpio))
		mask |= EPOLLIN | EPOLLRDNORM;

	return mask;
}

static long pn547_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct pn547_dev *dev = container_of(filp->private_data,
					     struct pn547_dev, miscdev);

	if (cmd != PN547_SET_PWR)
		return -ENOTTY;

	guard(mutex)(&dev->pwr_mutex);

	switch (arg) {
	case 0:
		pn547_enable_irq(dev, false);
		if (dev->firm_gpio)
			gpiod_set_value_cansleep(dev->firm_gpio, 0);
		if (dev->ven_gpio)
			gpiod_set_value_cansleep(dev->ven_gpio, 0);
		msleep(20);
		break;
	case 1:
		pn547_set_pvdd(dev, true);
		if (dev->firm_gpio)
			gpiod_set_value_cansleep(dev->firm_gpio, 0);
		if (dev->ven_gpio)
			gpiod_set_value_cansleep(dev->ven_gpio, 1);
		msleep(20);
		break;
	case 2:
		pn547_set_pvdd(dev, true);
		if (dev->firm_gpio)
			gpiod_set_value_cansleep(dev->firm_gpio, 1);
		if (dev->ven_gpio) {
			gpiod_set_value_cansleep(dev->ven_gpio, 1);
			msleep(10);
			gpiod_set_value_cansleep(dev->ven_gpio, 0);
			msleep(15);
			gpiod_set_value_cansleep(dev->ven_gpio, 1);
			msleep(10);
		}
		break;
	case 3:
		dev->cancel_read = true;
		wake_up(&dev->read_wq);
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int pn547_open(struct inode *inode, struct file *filp)
{
	struct pn547_dev *dev = container_of(filp->private_data,
					     struct pn547_dev, miscdev);

	guard(mutex)(&dev->pwr_mutex);
	return pn547_set_pvdd(dev, true);
}

static const struct file_operations pn547_fops = {
	.owner = THIS_MODULE,
	.open = pn547_open,
	.read = pn547_read,
	.write = pn547_write,
	.poll = pn547_poll,
	.unlocked_ioctl = pn547_ioctl,
	.compat_ioctl = pn547_ioctl,
};

static ssize_t pvdd_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct pn547_dev *nd = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", nd->pvdd_on ? 1 : 0);
}

static ssize_t pvdd_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct pn547_dev *nd = dev_get_drvdata(dev);
	unsigned int val = 0;

	if (!kstrtouint(buf, 0, &val)) {
		guard(mutex)(&nd->pwr_mutex);
		pn547_set_pvdd(nd, !!val);
	}
	return count;
}
static DEVICE_ATTR_RW(pvdd);

static ssize_t nfc_support_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "1\n");
}
static DEVICE_ATTR_RO(nfc_support);

static int pn547_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct pn547_dev *nd;
	int ret;

	nd = devm_kzalloc(dev, sizeof(*nd), GFP_KERNEL);
	if (!nd)
		return -ENOMEM;

	nd->client = client;
	nd->kbuf = devm_kzalloc(dev, PN547_MAX_BUFFER, GFP_KERNEL);
	if (!nd->kbuf)
		return -ENOMEM;

	nd->det_gpio = devm_a22_of_gpiod_get_optional(dev, "pn547,nfc-det-gpio",
						      GPIOD_IN, "pn547-det");
	if (IS_ERR(nd->det_gpio)) {
		if (PTR_ERR(nd->det_gpio) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		nd->det_gpio = NULL;
	} else if (nd->det_gpio && gpiod_get_value_cansleep(nd->det_gpio) == 0) {
		dev_info(dev, "NFC not populated (nfc-det=0)\n");
		return -ENODEV;
	}

	nd->irq_gpio = devm_a22_of_gpiod_get_optional(dev, "pn547,irq-gpio",
						      GPIOD_IN, "pn547-irq");
	if (IS_ERR(nd->irq_gpio))
		return PTR_ERR(nd->irq_gpio);

	nd->ven_gpio = devm_a22_of_gpiod_get_optional(dev, "pn547,ven-gpio",
						      GPIOD_OUT_LOW, "pn547-ven");
	if (IS_ERR(nd->ven_gpio))
		return PTR_ERR(nd->ven_gpio);

	nd->firm_gpio = devm_a22_of_gpiod_get_optional(dev, "pn547,firm-gpio",
						       GPIOD_OUT_LOW, "pn547-firm");
	if (IS_ERR(nd->firm_gpio))
		return PTR_ERR(nd->firm_gpio);

	nd->clk_req_gpio = devm_a22_of_gpiod_get_optional(dev, "pn547,clk_req-gpio",
							  GPIOD_IN, "pn547-clk-req");
	if (IS_ERR(nd->clk_req_gpio))
		nd->clk_req_gpio = NULL;

	nd->pvdd = devm_regulator_get_optional(dev, "nfc_pvdd");
	if (IS_ERR(nd->pvdd))
		nd->pvdd = NULL;

	ret = devm_mutex_init(dev, &nd->read_mutex);
	if (ret)
		return ret;
	ret = devm_mutex_init(dev, &nd->pwr_mutex);
	if (ret)
		return ret;
	init_waitqueue_head(&nd->read_wq);

	nd->irq = nd->irq_gpio ? gpiod_to_irq(nd->irq_gpio) : client->irq;
	if (nd->irq > 0) {
		nd->irq_enabled = true;
		ret = devm_request_threaded_irq(dev, nd->irq, NULL,
						pn547_irq_handler,
						IRQF_TRIGGER_HIGH | IRQF_ONESHOT,
						"pn547", nd);
		if (ret)
			return dev_err_probe(dev, ret, "failed to request IRQ\n");
		pn547_enable_irq(nd, false);
	}

	nd->miscdev.minor = MISC_DYNAMIC_MINOR;
	nd->miscdev.name = "pn547";
	nd->miscdev.fops = &pn547_fops;
	ret = misc_register(&nd->miscdev);
	if (ret)
		return ret;

	nd->nfc_class = class_create("nfc_sec");
	if (!IS_ERR(nd->nfc_class)) {
		nd->nfc_dev = device_create(nd->nfc_class, dev, 0, nd, "nfc");
		if (!IS_ERR(nd->nfc_dev)) {
			device_create_file(nd->nfc_dev, &dev_attr_pvdd);
			device_create_file(nd->nfc_dev, &dev_attr_nfc_support);
		}
	} else {
		nd->nfc_class = NULL;
	}

	i2c_set_clientdata(client, nd);
	dev_info(dev, "NXP PN547/SN100U NFC ready at /dev/pn547 (irq=%d)\n",
		 nd->irq);
	return 0;
}

static void pn547_remove(struct i2c_client *client)
{
	struct pn547_dev *nd = i2c_get_clientdata(client);

	if (nd->nfc_dev && !IS_ERR(nd->nfc_dev)) {
		device_remove_file(nd->nfc_dev, &dev_attr_pvdd);
		device_remove_file(nd->nfc_dev, &dev_attr_nfc_support);
		device_unregister(nd->nfc_dev);
	}
	if (nd->nfc_class)
		class_destroy(nd->nfc_class);
	misc_deregister(&nd->miscdev);
	pn547_set_pvdd(nd, false);
}

static const struct of_device_id pn547_of_match[] = {
	{ .compatible = "pn547" },
	{ .compatible = "nxp,pn547" },
	{ }
};
MODULE_DEVICE_TABLE(of, pn547_of_match);

static struct i2c_driver pn547_driver = {
	.driver = {
		.name = "pn547-a22",
		.of_match_table = pn547_of_match,
	},
	.probe = pn547_probe,
	.remove = pn547_remove,
};
module_i2c_driver(pn547_driver);

MODULE_DESCRIPTION("NXP PN547/SN100U NFC driver (Galaxy A22)");
MODULE_LICENSE("GPL");
