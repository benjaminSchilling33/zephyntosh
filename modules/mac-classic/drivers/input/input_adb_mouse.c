/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ADB mouse (handler 1/2). Register 0: byte 0 = bit 7 button (0 = down),
 * bits 6..0 = Y motion (7-bit two's complement, + = down); byte 1 = bit 7
 * second button (unused), bits 6..0 = X motion (+ = right). IM V ch. 20;
 * mac_rom se/os/adb_mgr.s:818-827 decodes X from byte 1 the same way.
 */

#define DT_DRV_COMPAT apple_adb_mouse

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adb.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>

struct adb_mouse_config {
	const struct device *bus;
	uint8_t addr;
};

struct adb_mouse_data {
	bool button;
};

static int sext7(uint8_t v)
{
	return (int)((int8_t)(uint8_t)(v << 1) >> 1);
}

static void adb_mouse_poll(const struct device *bus, uint8_t addr, const uint8_t *buf,
			   size_t len, void *user_data)
{
	const struct device *dev = user_data;
	struct adb_mouse_data *data = dev->data;
	int dy, dx;
	bool button;

	ARG_UNUSED(bus);
	ARG_UNUSED(addr);

	if (len < 2U) {
		return;
	}
	button = (buf[0] & 0x80) == 0U;
	dy = sext7(buf[0]);
	dx = sext7(buf[1]);

	bool btn_changed = button != data->button;

	if (dx != 0) {
		(void)input_report_rel(dev, INPUT_REL_X, dx, dy == 0 && !btn_changed, K_FOREVER);
	}
	if (dy != 0) {
		(void)input_report_rel(dev, INPUT_REL_Y, dy, !btn_changed, K_FOREVER);
	}
	if (btn_changed) {
		data->button = button;
		(void)input_report_key(dev, INPUT_BTN_LEFT, button, true, K_FOREVER);
	}
}

static int adb_mouse_init(const struct device *dev)
{
	const struct adb_mouse_config *cfg = dev->config;

	if (!device_is_ready(cfg->bus)) {
		return -ENODEV;
	}
	return adb_register_poll_handler(cfg->bus, cfg->addr, adb_mouse_poll, (void *)dev);
}

#define ADB_MOUSE_INIT(n)                                                                      \
	static const struct adb_mouse_config adb_mouse_config_##n = {                          \
		.bus = DEVICE_DT_GET(DT_INST_BUS(n)),                                          \
		.addr = DT_INST_REG_ADDR(n),                                                   \
	};                                                                                     \
	static struct adb_mouse_data adb_mouse_data_##n;                                       \
	DEVICE_DT_INST_DEFINE(n, adb_mouse_init, NULL, &adb_mouse_data_##n,                    \
			      &adb_mouse_config_##n, POST_KERNEL, CONFIG_INPUT_INIT_PRIORITY,  \
			      NULL);

DT_INST_FOREACH_STATUS_OKAY(ADB_MOUSE_INIT)
