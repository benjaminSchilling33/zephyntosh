/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ADB keyboard (Apple Standard / Extended). Register 0 (Talk R0) holds two
 * key transitions, one per byte: bit 7 = 1 key up / 0 key down, bits 6..0 =
 * keycode; 0xFF = no key. The Power key is reported alone in both bytes:
 * 0x7F 0x7F down, 0xFF 0xFF up (IM V ch. 20; mac_rom se/os/adb_mgr.s:830-865
 * reads the two bytes the same way). Caps Lock is a locking key: "down"
 * while locked.
 */

#define DT_DRV_COMPAT apple_adb_keyboard

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adb.h>
#include <zephyr/input/input.h>
#include <zephyr/input/input_adb.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <mac/entropy.h>

LOG_MODULE_REGISTER(input_adb_kbd, CONFIG_INPUT_LOG_LEVEL);

struct adb_kbd_config {
	const struct device *bus;
	uint8_t addr;
};

struct adb_kbd_data {
	uint8_t down[16]; /* ADB keycodes currently down */
	bool power_down;
	bool caps_locked;
};

static void report(const struct device *dev, uint16_t code, int32_t value)
{
	mac_entropy_add_timing(((uint32_t)code << 1) | (value ? 1U : 0U));
	(void)input_report_key(dev, code, value, true, K_FOREVER);
}

static void key_event(const struct device *dev, uint8_t b)
{
	struct adb_kbd_data *data = dev->data;
	uint8_t kc = b & 0x7F;
	bool pressed = (b & 0x80) == 0U;
	bool was = (data->down[kc >> 3] & BIT(kc & 7)) != 0U;
	uint16_t code = adb_keycode_to_input(kc);

	if (pressed) {
		data->down[kc >> 3] |= BIT(kc & 7);
	} else {
		data->down[kc >> 3] &= (uint8_t)~BIT(kc & 7);
	}

	if (code == 0U) {
		LOG_DBG("unmapped ADB keycode %02x", kc);
		return;
	}

	if (kc == ADB_KEY_CAPSLOCK) {
		if (data->caps_locked == pressed) {
			return;
		}
		data->caps_locked = pressed;
		if (IS_ENABLED(CONFIG_INPUT_ADB_KBD_CAPSLOCK_PULSE)) {
			report(dev, code, 1);
			report(dev, code, 0);
		} else {
			report(dev, code, pressed);
		}
		return;
	}

	if (pressed == was) {
		/* duplicate (e.g. keys re-reported after a Flush) */
		return;
	}
	report(dev, code, pressed);
}

static void adb_kbd_poll(const struct device *bus, uint8_t addr, const uint8_t *buf, size_t len,
			 void *user_data)
{
	const struct device *dev = user_data;
	struct adb_kbd_data *data = dev->data;

	ARG_UNUSED(bus);
	ARG_UNUSED(addr);

	if (len < 2U) {
		return;
	}
	if (buf[0] == ADB_KEY_POWER && buf[1] == ADB_KEY_POWER) {
		if (!data->power_down) {
			data->power_down = true;
			report(dev, INPUT_KEY_POWER, 1);
		}
		return;
	}
	if (buf[0] == 0xFF && buf[1] == 0xFF) {
		if (data->power_down) {
			data->power_down = false;
			report(dev, INPUT_KEY_POWER, 0);
		}
		return;
	}
	for (size_t i = 0; i < 2U; i++) {
		if (buf[i] != 0xFF) {
			key_event(dev, buf[i]);
		}
	}
}

bool input_adb_kbd_caps_locked(const struct device *dev)
{
	const struct adb_kbd_data *data = dev->data;

	return data->caps_locked;
}

static int adb_kbd_init(const struct device *dev)
{
	const struct adb_kbd_config *cfg = dev->config;

	if (!device_is_ready(cfg->bus)) {
		return -ENODEV;
	}
	return adb_register_poll_handler(cfg->bus, cfg->addr, adb_kbd_poll, (void *)dev);
}

#define ADB_KBD_INIT(n)                                                                        \
	static const struct adb_kbd_config adb_kbd_config_##n = {                              \
		.bus = DEVICE_DT_GET(DT_INST_BUS(n)),                                          \
		.addr = DT_INST_REG_ADDR(n),                                                   \
	};                                                                                     \
	static struct adb_kbd_data adb_kbd_data_##n;                                           \
	DEVICE_DT_INST_DEFINE(n, adb_kbd_init, NULL, &adb_kbd_data_##n, &adb_kbd_config_##n,   \
			      POST_KERNEL, CONFIG_INPUT_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(ADB_KBD_INIT)
