// SPDX-License-Identifier: GPL-2.0-only OR MIT
// Copyright (C) 2026 Akihiro Kuramoto
/*
 * Minimal driver for the touch part of the Chipone ICNL9951R TDDI on the
 * SGIN T10S tablet. It speaks the "TCS" I2C protocol of Chipone's GPL
 * driver (cts_tcs.c), and only reads coordinates: no firmware update,
 * no gestures, no sysfs. The protocol (command numbers, the request and
 * reply framing, the touch event codes) was learned from that driver as
 * ported to mainline by Kevin Kreiser (https://github.com/kevinkreiser/chipone_tddi,
 * from Motorola's chipone_tddi_mmi_v2). This file is new code;
 * the coordinate record below was read on the tablet.
 *
 * Request: cmd(le16, bit13 cleared) len(le16) ~sum(those 4 bytes) 0x01
 * Reply:   data[len] ecode cmd(le16) check(2)
 * Coordinates (cmd 0x4103), as observed on this panel:
 *   byte 1: 0x50 | number of touches (the high nibble looks like the
 *           record size, 5)
 *   from byte 3, 5 bytes per touch:
 *     [id << 4 | event (1 down 2 move 3 stay 4 up)],
 *     [x11:8 << 4 | y11:8], y7:0, x7:0, pressure
 */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>

#define TCS_CMD_FW_ID		0x4003
#define TCS_CMD_XY_INFO		0x4007
#define TCS_CMD_COORDS		0x4103
#define TCS_TAIL_LEN		5
#define TCS_TOUCH_LEN		112
#define TCS_MAX_TOUCH		10
#define TCS_EV_UP		4
#define TCS_POLL_MS		10
#define TCS_PROBE_TRIES		50
#define TCS_PROBE_WAIT_MS	100

struct chipone_tcs {
	struct i2c_client *client;
	struct input_dev *input;
	struct touchscreen_properties prop;
	u8 buf[TCS_TOUCH_LEN + TCS_TAIL_LEN];
};

static int tcs_read(struct chipone_tcs *ts, u16 cmd, u8 *buf, u16 len)
{
	struct i2c_client *client = ts->client;
	u8 tx[6];
	struct i2c_msg msgs[2] = {
		{ .addr = client->addr, .flags = 0, .len = sizeof(tx), .buf = tx },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = len + TCS_TAIL_LEN, .buf = buf },
	};
	int ret;

	cmd &= ~BIT(13);
	tx[0] = cmd & 0xff;
	tx[1] = cmd >> 8;
	tx[2] = len & 0xff;
	tx[3] = len >> 8;
	tx[4] = ~(tx[0] + tx[1] + tx[2] + tx[3]);
	tx[5] = 1;

	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret != ARRAY_SIZE(msgs))
		return ret < 0 ? ret : -EIO;
	if (buf[len]) {
		dev_dbg(&client->dev, "cmd %04x ecode %02x\n", cmd, buf[len]);
		return -EIO;
	}
	return 0;
}

static void tcs_report(struct chipone_tcs *ts)
{
	u8 *b = ts->buf;
	int n, i;

	if (tcs_read(ts, TCS_CMD_COORDS, b, TCS_TOUCH_LEN))
		return;

	n = min_t(int, b[1] & 0x0f, TCS_MAX_TOUCH);
	for (i = 0; i < n; i++) {
		u8 *p = b + 3 + 5 * i;
		unsigned int id = p[0] >> 4, ev = p[0] & 0x0f;
		unsigned int x = ((p[1] >> 4) << 8) | p[3];
		unsigned int y = ((p[1] & 0x0f) << 8) | p[2];

		if (ev == TCS_EV_UP || id >= TCS_MAX_TOUCH)
			continue;
		input_mt_slot(ts->input, id);
		input_mt_report_slot_state(ts->input, MT_TOOL_FINGER, true);
		touchscreen_report_pos(ts->input, &ts->prop, x, y, true);
		input_report_abs(ts->input, ABS_MT_PRESSURE, p[4]);
	}
	input_mt_sync_frame(ts->input);
	input_sync(ts->input);
}

static irqreturn_t tcs_irq(int irq, void *dev_id)
{
	tcs_report(dev_id);
	return IRQ_HANDLED;
}

static void tcs_poll(struct input_dev *input)
{
	tcs_report(input_get_drvdata(input));
}

static int tcs_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct chipone_tcs *ts;
	u8 info[10 + TCS_TAIL_LEN];
	unsigned int max_x = 1279, max_y = 799;
	u16 fw_id;
	int ret, i;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;
	ts->client = client;

	/*
	 * Touch and display share one chip, and the panel driver resets and initialises it.
	 * Until that is over the chip does not answer, so keep asking for up to 5 seconds.
	 */
	for (i = 0; i < TCS_PROBE_TRIES; i++) {
		ret = tcs_read(ts, TCS_CMD_FW_ID, info, 4);
		if (!ret)
			break;
		msleep(TCS_PROBE_WAIT_MS);
	}
	if (ret)
		return dev_err_probe(dev, ret, "no reply to TCS fw id\n");
	if (i)
		dev_dbg(dev, "TCS answered after %d ms\n", i * TCS_PROBE_WAIT_MS);
	fw_id = info[0] | (info[1] << 8);

	if (!tcs_read(ts, TCS_CMD_XY_INFO, info, 10)) {
		max_x = (info[0] | (info[1] << 8));
		max_y = (info[2] | (info[3] << 8));
	}
	dev_info(dev, "chipone tcs fw id %04x, %ux%u, %s\n", fw_id,
		 max_x + 1, max_y + 1, client->irq > 0 ? "irq" : "polling");

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;
	ts->input->name = "Chipone TDDI touchscreen";
	ts->input->id.bustype = BUS_I2C;
	input_set_drvdata(ts->input, ts);

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, max_x, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, max_y, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_PRESSURE, 0, 255, 0, 0);
	touchscreen_parse_properties(ts->input, true, &ts->prop);

	ret = input_mt_init_slots(ts->input, TCS_MAX_TOUCH,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	if (client->irq <= 0) {
		ret = input_setup_polling(ts->input, tcs_poll);
		if (ret)
			return ret;
		input_set_poll_interval(ts->input, TCS_POLL_MS);
	}

	ret = input_register_device(ts->input);
	if (ret)
		return ret;

	if (client->irq > 0) {
		ret = devm_request_threaded_irq(dev, client->irq, NULL, tcs_irq,
						IRQF_ONESHOT, "chipone-tcs", ts);
		if (ret)
			return dev_err_probe(dev, ret, "irq %d\n", client->irq);
	}
	return 0;
}

static const struct of_device_id tcs_of_match[] = {
	{ .compatible = "chipone,icnl9951r-ts" },
	{ }
};
MODULE_DEVICE_TABLE(of, tcs_of_match);

static const struct i2c_device_id tcs_id[] = {
	{ "chipone-tcs" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, tcs_id);

static struct i2c_driver tcs_driver = {
	.driver = {
		.name = "chipone-tcs",
		.of_match_table = tcs_of_match,
	},
	.probe = tcs_probe,
	.id_table = tcs_id,
};
module_i2c_driver(tcs_driver);

MODULE_DESCRIPTION("Minimal Chipone TDDI (TCS protocol) touchscreen driver");
MODULE_LICENSE("Dual MIT/GPL");
