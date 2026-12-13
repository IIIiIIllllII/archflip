// SPDX-License-Identifier: GPL-2.0-only
/* STMicroelectronics FTS9CU80F I2C touchscreen driver */

#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#define FTS_CMD_FORCE_CALIBRATION	0x13
#define FTS_CMD_SET_GET_TOUCHTYPE	0x30
#define FTS_READ_DEVICE_ID	0x22
#define FTS_READ_ONE_EVENT	0x60
#define FTS_READ_ALL_EVENT	0x61
#define FTS_CLEAR_ALL_EVENTS	0x62
#define FTS_SET_SCAN_MODE	0xa0

#define FTS_MAX_FINGERS		10
#define FTS_FIFO_MAX		31
#define FTS_EVENT_SIZE		16
#define FTS_MAX_COORD		4095

#define FTS_COORDINATE_EVENT		0
#define FTS_STATUS_EVENT		1
#define FTS_EVENT_STATUSTYPE_ERROR	1
#define FTS_ERR_EVENT_QUEUE_FULL	0x01

#define FTS_EVENT_TOUCHTYPE_NORMAL	0
#define FTS_EVENT_TOUCHTYPE_GLOVE	3
#define FTS_EVENT_TOUCHTYPE_PALM	5
#define FTS_EVENT_TOUCHTYPE_WET		6

#define FTS_PRESS		1
#define FTS_MOVE		2
#define FTS_RELEASE		3

struct fts_data {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	struct regulator_bulk_data avdd;
	struct regulator_bulk_data vdd;
	struct mutex lock;
	struct delayed_work release_work;
	unsigned long active_slots;
	u8 cmd_buf[3];
	u8 fifo_buf[FTS_FIFO_MAX * FTS_EVENT_SIZE];
};

static int fts_read(struct fts_data *ts, u8 cmd, u8 *buf, u16 len)
{
	struct i2c_client *client = ts->client;
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = 1, .buf = ts->cmd_buf },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = len, .buf = buf },
	};
	int ret;

	ts->cmd_buf[0] = cmd;
	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(msgs) ? 0 : -EIO;
}

static int fts_write(struct fts_data *ts, int len)
{
	int ret = i2c_master_send(ts->client, ts->cmd_buf, len);

	if (ret < 0)
		return ret;
	return ret == len ? 0 : -EIO;
}

static int fts_set_scan(struct fts_data *ts, bool enable)
{
	ts->cmd_buf[0] = FTS_SET_SCAN_MODE;
	ts->cmd_buf[1] = 0x00;
	ts->cmd_buf[2] = enable ? 0x01 : 0x00;
	return fts_write(ts, 3);
}

static void fts_sync_frame(struct input_dev *input, unsigned long *dirty_slots)
{
	if (*dirty_slots) {
		input_mt_report_pointer_emulation(input, false);
		input_sync(input);
		*dirty_slots = 0;
	}
}

static void fts_report_event(struct fts_data *ts, const u8 *event,
			     unsigned long *dirty_slots)
{
	struct input_dev *input = ts->input;
	unsigned int eid = event[0] & 0x03;
	unsigned int slot;
	unsigned int state = event[0] >> 6;
	unsigned int ttype, x, y;

	if (eid == FTS_STATUS_EVENT &&
	    ((event[0] >> 2) & 0x0f) == FTS_EVENT_STATUSTYPE_ERROR &&
	    event[1] == FTS_ERR_EVENT_QUEUE_FULL) {
		fts_sync_frame(input, dirty_slots);
		for_each_set_bit(slot, &ts->active_slots, FTS_MAX_FINGERS) {
			input_mt_slot(input, slot);
			input_mt_report_slot_state(input, MT_TOOL_FINGER, false);
		}
		*dirty_slots = ts->active_slots;
		ts->active_slots = 0;
		fts_sync_frame(input, dirty_slots);
		return;
	}

	slot = (event[0] >> 2) & 0x0f;
	if (eid != FTS_COORDINATE_EVENT || slot >= FTS_MAX_FINGERS)
		return;
	if (state != FTS_PRESS && state != FTS_MOVE && state != FTS_RELEASE)
		return;

	ttype = ((event[6] >> 6) << 2) | (event[7] >> 6);
	if (ttype != FTS_EVENT_TOUCHTYPE_NORMAL && ttype != FTS_EVENT_TOUCHTYPE_GLOVE &&
	    ttype != FTS_EVENT_TOUCHTYPE_PALM && ttype != FTS_EVENT_TOUCHTYPE_WET)
		return;

	if (test_bit(slot, dirty_slots))
		fts_sync_frame(input, dirty_slots);
	__set_bit(slot, dirty_slots);
	input_mt_slot(input, slot);
	input_mt_report_slot_state(input, MT_TOOL_FINGER, state != FTS_RELEASE);
	if (state != FTS_RELEASE) {
		__set_bit(slot, &ts->active_slots);
		x = (event[1] << 4) | (event[3] >> 4);
		y = (event[2] << 4) | (event[3] & 0x0f);
		touchscreen_report_pos(input, &ts->prop, x, y, true);
		input_report_abs(input, ABS_MT_TOUCH_MAJOR, event[4]);
		input_report_abs(input, ABS_MT_TOUCH_MINOR, event[5]);
		input_report_abs(input, ABS_MT_PRESSURE, event[6] & 0x3f);
	} else {
		__clear_bit(slot, &ts->active_slots);
	}
}

static void fts_drain_fifo(struct fts_data *ts)
{
	unsigned long dirty_slots = 0;
	u8 *buf = ts->fifo_buf;
	unsigned int i, left;
	int ret;

	mutex_lock(&ts->lock);
	ret = fts_read(ts, FTS_READ_ONE_EVENT, buf, FTS_EVENT_SIZE);
	if (ret)
		goto out;

	left = buf[7] & 0x1f;
	if (left >= FTS_FIFO_MAX)
		left = FTS_FIFO_MAX - 1;
	if (!buf[0] && !left) {
		dev_info_ratelimited(&ts->client->dev, "empty evt0=%8ph\n", buf);
		goto out;
	}
	if ((buf[0] & 0x03) != FTS_COORDINATE_EVENT)
		dev_info_ratelimited(&ts->client->dev, "non-coord evt0=%8ph left=%u\n", buf, left);

	if (left) {
		ret = fts_read(ts, FTS_READ_ALL_EVENT, buf + FTS_EVENT_SIZE,
			       left * FTS_EVENT_SIZE);
		if (ret)
			left = 0; /* Only the first record was read successfully. */
	}
	for (i = 0; i <= left; i++)
		fts_report_event(ts, buf + i * FTS_EVENT_SIZE, &dirty_slots);
	fts_sync_frame(ts->input, &dirty_slots);

out:
	if (ret)
		dev_err_ratelimited(&ts->client->dev, "FIFO read failed: %d\n", ret);
	if (ts->active_slots)
		mod_delayed_work(system_wq, &ts->release_work, msecs_to_jiffies(16));
	mutex_unlock(&ts->lock);
}

static void fts_release_work(struct work_struct *work)
{
	struct fts_data *ts = container_of(work, struct fts_data, release_work.work);

	fts_drain_fifo(ts);
}

static irqreturn_t fts_irq_thread(int irq, void *data)
{
	fts_drain_fifo(data);
	return IRQ_HANDLED;
}

static void fts_disable_supply(void *data)
{
	regulator_bulk_disable(1, data);
}

static int fts_enable_supply(struct device *dev, struct regulator_bulk_data *rail,
			     const char *name)
{
	int ret;

	rail->supply = name;
	ret = devm_regulator_bulk_get(dev, 1, rail);
	if (ret)
		return ret;

	ret = regulator_bulk_enable(1, rail);
	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, fts_disable_supply, rail);
}

static int fts_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct input_dev *input;
	struct fts_data *ts;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->client = client;
	mutex_init(&ts->lock);
	INIT_DELAYED_WORK(&ts->release_work, fts_release_work);
	i2c_set_clientdata(client, ts);

	if (of_property_present(dev->of_node, "avdd-supply")) {
		ret = fts_enable_supply(dev, &ts->avdd, "avdd");
		if (ret)
			return dev_err_probe(dev, ret, "failed to enable avdd\n");
		usleep_range(1000, 2000);
	}
	if (of_property_present(dev->of_node, "vdd-supply")) {
		ret = fts_enable_supply(dev, &ts->vdd, "vdd");
		if (ret)
			return dev_err_probe(dev, ret, "failed to enable vdd\n");
	}
	usleep_range(5000, 6000);

	ret = fts_read(ts, FTS_READ_DEVICE_ID, ts->fifo_buf, 3);
	if (ret)
		return dev_err_probe(dev, ret, "device ID read failed\n");
	dev_info(dev, "device ID %3ph\n", ts->fifo_buf);

	ts->cmd_buf[0] = FTS_CMD_SET_GET_TOUCHTYPE;
	ts->cmd_buf[1] = 0x61; /* Touch, palm and wet */
	ts->cmd_buf[2] = 0x00;
	ret = fts_write(ts, 3);
	if (ret)
		return dev_err_probe(dev, ret, "touch type setup failed\n");
	msleep(10);

	ts->cmd_buf[0] = FTS_CMD_FORCE_CALIBRATION;
	ret = fts_write(ts, 1);
	if (ret)
		return dev_err_probe(dev, ret, "calibration command failed\n");
	msleep(50);

	ts->cmd_buf[0] = FTS_CLEAR_ALL_EVENTS;
	ret = fts_write(ts, 1);
	if (ret)
		return dev_err_probe(dev, ret, "FIFO clear failed\n");

	input = devm_input_allocate_device(dev);
	if (!input)
		return -ENOMEM;
	ts->input = input;
	input->name = "STMicroelectronics FTS9CU80F";
	input->id.bustype = BUS_I2C;
	input_set_abs_params(input, ABS_MT_POSITION_X, 0, FTS_MAX_COORD, 0, 0);
	input_set_abs_params(input, ABS_MT_POSITION_Y, 0, FTS_MAX_COORD, 0, 0);
	input_set_abs_params(input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(input, ABS_MT_TOUCH_MINOR, 0, 255, 0, 0);
	input_set_abs_params(input, ABS_MT_PRESSURE, 0, 63, 0, 0);
	touchscreen_parse_properties(input, true, &ts->prop);
	ret = input_mt_init_slots(input, FTS_MAX_FINGERS, INPUT_MT_DIRECT);
	if (ret)
		return ret;

	ret = input_register_device(input);
	if (ret)
		return ret;

	ret = fts_set_scan(ts, true);
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable scanning\n");

	ret = devm_request_threaded_irq(dev, client->irq, NULL, fts_irq_thread,
					IRQF_ONESHOT | IRQF_TRIGGER_LOW,
					dev_name(dev), ts);
	if (ret) {
		fts_set_scan(ts, false);
		return dev_err_probe(dev, ret, "IRQ request failed\n");
	}

	return 0;
}

static void fts_remove(struct i2c_client *client)
{
	struct fts_data *ts = i2c_get_clientdata(client);
	int ret;

	disable_irq(client->irq);
	cancel_delayed_work_sync(&ts->release_work);
	ret = fts_set_scan(ts, false);
	if (ret)
		dev_warn(&client->dev, "failed to stop scanning: %d\n", ret);
}

static const struct of_device_id fts_of_match[] = {
	{ .compatible = "st,fts9cu80f" },
	{ }
};
MODULE_DEVICE_TABLE(of, fts_of_match);

static struct i2c_driver fts_driver = {
	.driver = {
		.name = "stm-fts9cu80f",
		.of_match_table = fts_of_match,
	},
	.probe = fts_probe,
	.remove = fts_remove,
};
module_i2c_driver(fts_driver);

MODULE_DESCRIPTION("STMicroelectronics FTS9CU80F touchscreen driver");
MODULE_LICENSE("GPL");
