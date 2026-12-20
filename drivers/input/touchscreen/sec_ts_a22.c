// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung Galaxy A22 dual-source touchscreen driver (SEC 16-byte protocol).
 *
 * Supports both A22 touchscreen panels without reflashing IC firmware:
 *   - STM FTS5CU56A ("stm,stm_ts", I2C 0x49, GPIO28 == 0)
 *   - Melfas MSS100 ("melfas,melfas_ts", I2C 0x48, GPIO28 == 1)
 *
 * Exposes standard Linux MT-B input plus /sys/class/sec/tsp sysfs entries
 * for vendor.samsung.hardware.sysinput@1.3-service compatibility.
 */

#include <linux/a22_of_gpio.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#define SEC_TS_EVENT_SIZE		16
#define SEC_TS_MAX_TOUCH		10
#define SEC_TS_MAX_X			4095
#define SEC_TS_MAX_Y			4095

/* STM FTS5CU56A commands */
#define STM_CMD_SENSE_ON		0x10
#define STM_CMD_SENSE_OFF		0x11
#define STM_CMD_READ_DEV_ID		0x22
#define STM_CMD_READ_ONE_EVENT		0x60
#define STM_CMD_READ_ALL_EVENT		0x61
#define STM_CMD_CLEAR_EVENTS		0x62

/* Melfas MSS100 2-byte registers */
#define MELFAS_R0_INFO			0x01
#define MELFAS_R1_INFO_IC_ID		0x70
#define MELFAS_R0_EVENT			0x02
#define MELFAS_R1_EVENT_INFO		0x10
#define MELFAS_R1_EVENT_DATA		0x11
#define MELFAS_R0_CTRL			0x06
#define MELFAS_R1_CTRL_POWER_STATE	0x13

enum sec_ts_ic {
	SEC_TS_STM,
	SEC_TS_MELFAS,
};

struct sec_ts_data {
	struct i2c_client *client;
	struct input_dev *input;
	struct regulator *io_ldo;
	struct regulator *avdd_ldo;
	struct gpio_desc *irq_gpio;
	struct gpio_desc *icid_gpio;
	struct mutex lock;
	enum sec_ts_ic ic;
	int irq;
	u32 max_x;
	u32 max_y;
	bool enabled;
	u8 event_buf[SEC_TS_EVENT_SIZE * 16];
	struct class *sec_class;
	struct device *tsp_dev;
};

static int sec_ts_i2c_read(struct i2c_client *client, const u8 *cmd,
			   u16 cmd_len, u8 *buf, u16 len)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = client->addr,
			.flags = 0,
			.len = cmd_len,
			.buf = (u8 *)cmd,
		},
		{
			.addr = client->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
		},
	};
	int ret;

	ret = i2c_transfer(client->adapter, msgs, 2);
	return (ret == 2) ? 0 : (ret < 0 ? ret : -EIO);
}

static int sec_ts_i2c_write(struct i2c_client *client, const u8 *cmd, u16 len)
{
	int ret;

	ret = i2c_master_send(client, cmd, len);
	return (ret == len) ? 0 : (ret < 0 ? ret : -EIO);
}

static void sec_ts_report_event(struct sec_ts_data *ts, const u8 *ev)
{
	u8 eid = ev[0] & 0x03;
	u8 tid = (ev[0] >> 2) & 0x0f;
	u8 tchsta = (ev[0] >> 6) & 0x03;
	int x, y;

	if (eid != 0)
		return;

	if (ts->ic == SEC_TS_MELFAS) {
		if (tid == 0)
			return;
		tid--;
	}

	if (tid >= SEC_TS_MAX_TOUCH)
		return;

	x = (ev[1] << 4) | ((ev[3] >> 4) & 0x0f);
	y = (ev[2] << 4) | (ev[3] & 0x0f);

	input_mt_slot(ts->input, tid);
	if (tchsta == 1 || tchsta == 2) {
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
		input_report_abs(ts->input, ABS_MT_POSITION_X,
				 min_t(int, x, ts->max_x));
		input_report_abs(ts->input, ABS_MT_POSITION_Y,
				 min_t(int, y, ts->max_y));
		input_report_abs(ts->input, ABS_MT_TOUCH_MAJOR, ev[4]);
		input_report_abs(ts->input, ABS_MT_TOUCH_MINOR, ev[5]);
	} else {
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, false);
	}
}

static irqreturn_t sec_ts_irq_handler(int irq, void *data)
{
	struct sec_ts_data *ts = data;
	u8 cmd[2];
	u8 info = 0;
	u8 count;
	int i, ret;

	guard(mutex)(&ts->lock);

	if (ts->ic == SEC_TS_STM) {
		cmd[0] = STM_CMD_READ_ONE_EVENT;
		ret = sec_ts_i2c_read(ts->client, cmd, 1, ts->event_buf,
				      SEC_TS_EVENT_SIZE);
		if (ret)
			return IRQ_HANDLED;

		sec_ts_report_event(ts, ts->event_buf);
		count = ts->event_buf[7] & 0x1f;
		if (count > 0) {
			count = min_t(u8, count, 15);
			cmd[0] = STM_CMD_READ_ALL_EVENT;
			ret = sec_ts_i2c_read(ts->client, cmd, 1,
					      ts->event_buf,
					      count * SEC_TS_EVENT_SIZE);
			if (!ret) {
				for (i = 0; i < count; i++)
					sec_ts_report_event(ts,
							    ts->event_buf +
							    i * SEC_TS_EVENT_SIZE);
			}
		}
	} else {
		cmd[0] = MELFAS_R0_EVENT;
		cmd[1] = MELFAS_R1_EVENT_INFO;
		ret = sec_ts_i2c_read(ts->client, cmd, 2, &info, 1);
		if (ret || (info & 0x80))
			return IRQ_HANDLED;

		count = min_t(u8, info & 0x7f, 16);
		if (count == 0)
			return IRQ_HANDLED;

		cmd[1] = MELFAS_R1_EVENT_DATA;
		ret = sec_ts_i2c_read(ts->client, cmd, 2, ts->event_buf,
				      count * SEC_TS_EVENT_SIZE);
		if (ret)
			return IRQ_HANDLED;

		for (i = 0; i < count; i++)
			sec_ts_report_event(ts, ts->event_buf +
					    i * SEC_TS_EVENT_SIZE);
	}

	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
	return IRQ_HANDLED;
}

static int sec_ts_hw_enable(struct sec_ts_data *ts, bool enable)
{
	int ret;

	if (ts->ic == SEC_TS_STM) {
		u8 cmd = enable ? STM_CMD_SENSE_ON : STM_CMD_SENSE_OFF;

		ret = sec_ts_i2c_write(ts->client, &cmd, 1);
	} else {
		u8 cmd[3] = {
			MELFAS_R0_CTRL,
			MELFAS_R1_CTRL_POWER_STATE,
			enable ? 0 : 1,
		};

		ret = sec_ts_i2c_write(ts->client, cmd, 3);
	}

	if (!ret)
		ts->enabled = enable;

	return ret;
}

static ssize_t enabled_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct sec_ts_data *ts = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", ts->enabled ? 1 : 0);
}

static ssize_t enabled_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct sec_ts_data *ts = dev_get_drvdata(dev);
	unsigned int val = 0;

	if (!kstrtouint(buf, 0, &val)) {
		guard(mutex)(&ts->lock);
		sec_ts_hw_enable(ts, !!val);
	}
	return count;
}
static DEVICE_ATTR_RW(enabled);

static ssize_t cmd_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	return count;
}
static DEVICE_ATTR_WO(cmd);

static int sec_ts_power_on(struct sec_ts_data *ts)
{
	struct device *dev = &ts->client->dev;
	int ret;

	ts->io_ldo = devm_regulator_get_optional(dev, "tsp_io_ldo");
	if (IS_ERR(ts->io_ldo))
		ts->io_ldo = NULL;

	ts->avdd_ldo = devm_regulator_get_optional(dev, "tsp_avdd_ldo");
	if (IS_ERR(ts->avdd_ldo))
		ts->avdd_ldo = NULL;

	if (ts->io_ldo) {
		ret = regulator_enable(ts->io_ldo);
		if (ret)
			return ret;
		usleep_range(1000, 2000);
	}

	if (ts->avdd_ldo) {
		ret = regulator_enable(ts->avdd_ldo);
		if (ret)
			return ret;
		msleep(ts->ic == SEC_TS_STM ? 35 : 90);
	}

	return 0;
}

static int sec_ts_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct device_node *np = dev->of_node;
	struct sec_ts_data *ts;
	u32 icid_match = 0;
	u32 coords[2];
	u8 id_buf[8] = {};
	u8 cmd[2];
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->client = client;
	ts->ic = (enum sec_ts_ic)(uintptr_t)of_device_get_match_data(dev);
	ts->max_x = SEC_TS_MAX_X;
	ts->max_y = SEC_TS_MAX_Y;

	if (!of_property_read_u32_array(np, "sec,max_coords", coords, 2) &&
	    coords[0] > 0 && coords[1] > 0) {
		ts->max_x = coords[0] - 1;
		ts->max_y = coords[1] - 1;
	}

	/* Honor dual-source ICID GPIO28 (0=STM, 1=Melfas) when present */
	ts->icid_gpio = devm_a22_of_gpiod_get_optional(dev, "sec,tsp-icid_gpio",
						       GPIOD_IN, "sec-ts-icid");
	if (IS_ERR(ts->icid_gpio)) {
		if (PTR_ERR(ts->icid_gpio) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		ts->icid_gpio = NULL;
	} else if (ts->icid_gpio &&
		   !of_property_read_u32(np, "sec,icid_match_value", &icid_match)) {
		int gpio_val = gpiod_get_value_cansleep(ts->icid_gpio);

		if (gpio_val >= 0 && (u32)gpio_val != icid_match) {
			dev_info(dev, "ICID mismatch (gpio=%d want=%u), skipping\n",
				 gpio_val, icid_match);
			return -ENODEV;
		}
	}

	ret = sec_ts_power_on(ts);
	if (ret)
		return dev_err_probe(dev, ret, "failed to power on touch rails\n");

	/* Probe IC over I2C without touching/reflashing flash firmware */
	if (ts->ic == SEC_TS_STM) {
		cmd[0] = STM_CMD_READ_DEV_ID;
		ret = sec_ts_i2c_read(client, cmd, 1, id_buf, 5);
		if (ret)
			return dev_err_probe(dev, ret, "STM FTS5CU56A not responding\n");
		cmd[0] = STM_CMD_CLEAR_EVENTS;
		sec_ts_i2c_write(client, cmd, 1);
	} else {
		cmd[0] = MELFAS_R0_INFO;
		cmd[1] = MELFAS_R1_INFO_IC_ID;
		ret = sec_ts_i2c_read(client, cmd, 2, id_buf, 2);
		if (ret)
			return dev_err_probe(dev, ret, "Melfas MSS100 not responding\n");
	}

	ret = devm_mutex_init(dev, &ts->lock);
	if (ret)
		return ret;

	ts->irq = client->irq;
	if (ts->irq <= 0) {
		ts->irq_gpio = devm_a22_of_gpiod_get_optional(dev, "sec,irq_gpio",
							      GPIOD_IN,
							      "sec-ts-irq");
		if (IS_ERR(ts->irq_gpio))
			return PTR_ERR(ts->irq_gpio);
		if (ts->irq_gpio)
			ts->irq = gpiod_to_irq(ts->irq_gpio);
	}

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = (ts->ic == SEC_TS_STM) ? "sec_touchscreen_stm" :
						   "sec_touchscreen_melfas";
	ts->input->id.bustype = BUS_I2C;
	ts->input->dev.parent = dev;

	__set_bit(EV_ABS, ts->input->evbit);
	__set_bit(EV_KEY, ts->input->evbit);
	__set_bit(BTN_TOUCH, ts->input->keybit);

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, ts->max_x, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, ts->max_y, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MINOR, 0, 255, 0, 0);

	ret = input_mt_init_slots(ts->input, SEC_TS_MAX_TOUCH,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	ret = input_register_device(ts->input);
	if (ret)
		return ret;

	i2c_set_clientdata(client, ts);
	sec_ts_hw_enable(ts, true);

	if (ts->irq > 0) {
		ret = devm_request_threaded_irq(dev, ts->irq, NULL,
						sec_ts_irq_handler,
						IRQF_TRIGGER_LOW | IRQF_ONESHOT,
						"sec_ts_a22", ts);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to request touch IRQ %d\n",
					     ts->irq);
	}

	ts->sec_class = class_create("sec");
	if (!IS_ERR(ts->sec_class)) {
		ts->tsp_dev = device_create(ts->sec_class, dev, 0, ts, "tsp");
		if (!IS_ERR(ts->tsp_dev)) {
			device_create_file(ts->tsp_dev, &dev_attr_enabled);
			device_create_file(ts->tsp_dev, &dev_attr_cmd);
		}
	} else {
		ts->sec_class = NULL;
	}

	dev_info(dev, "%s touchscreen probed (max=%ux%u, irq=%d, id=%*ph)\n",
		 (ts->ic == SEC_TS_STM) ? "STM FTS5CU56A" : "Melfas MSS100",
		 ts->max_x + 1, ts->max_y + 1, ts->irq, 4, id_buf);
	return 0;
}

static void sec_ts_remove(struct i2c_client *client)
{
	struct sec_ts_data *ts = i2c_get_clientdata(client);

	if (ts->tsp_dev && !IS_ERR(ts->tsp_dev)) {
		device_remove_file(ts->tsp_dev, &dev_attr_enabled);
		device_remove_file(ts->tsp_dev, &dev_attr_cmd);
		device_unregister(ts->tsp_dev);
	}
	if (ts->sec_class)
		class_destroy(ts->sec_class);
}

static const struct of_device_id sec_ts_of_match[] = {
	{ .compatible = "stm,stm_ts", .data = (void *)SEC_TS_STM },
	{ .compatible = "melfas,melfas_ts", .data = (void *)SEC_TS_MELFAS },
	{ }
};
MODULE_DEVICE_TABLE(of, sec_ts_of_match);

static struct i2c_driver sec_ts_driver = {
	.driver = {
		.name = "sec-ts-a22",
		.of_match_table = sec_ts_of_match,
	},
	.probe = sec_ts_probe,
	.remove = sec_ts_remove,
};
module_i2c_driver(sec_ts_driver);

MODULE_DESCRIPTION("Samsung Galaxy A22 dual-source SEC touchscreen driver");
MODULE_LICENSE("GPL");
