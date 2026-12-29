/*
 * ADB keyboard echo for the compact Macintosh: every key press is turned
 * into a character with the Mac/US keymap helper and printed (printk goes
 * to the mactext screen console and SCC A). Command-. and Control-C print
 * "^C" (cancel); mouse motion is summed up on the status line and, for the
 * emulator test, in adb_echo_mouse.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/drivers/adb.h>
#include <zephyr/input/input.h>
#include <zephyr/input/input_adb.h>
#include <zephyr/kernel.h>

/* Test marker for the emulator run */
#define ECHO_MARKER "ADB-ECHO-READY"

static const struct device *const kbd = DEVICE_DT_GET(DT_NODELABEL(adb_kbd));
static struct mac_keymap_state km;

static void kbd_cb(struct input_event *evt, void *user_data)
{
	int32_t r;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	if (mac_keymap_update(&km, evt->code, evt->value) || evt->value == 0) {
		return;
	}
	if (mac_keymap_is_cancel(&km, evt->code)) {
		printk("^C\n");
		return;
	}
	r = mac_keymap_translate(&km, evt->code);
	if (r < 0) {
		printk("<key %u>", evt->code);
		return;
	}
	if (r & MAC_KEYMAP_CMD) {
		printk("<cmd-%c>", (char)(r & 0x7F));
		return;
	}
	switch (r & MAC_KEYMAP_CHAR_MASK) {
	case '\r':
		printk("\n");
		break;
	case 0x08:
		printk("\b \b");
		break;
	default:
		if ((r & MAC_KEYMAP_CHAR_MASK) < 0x20) {
			printk("^%c", (char)((r & 0x1F) + '@'));
		} else if ((r & MAC_KEYMAP_CHAR_MASK) < 0x80) {
			printk("%c", (char)(r & 0x7F));
		} else {
			printk("<%x>", (unsigned int)(r & MAC_KEYMAP_CHAR_MASK));
		}
		break;
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(adb_kbd)), kbd_cb, NULL);

static int mouse_x, mouse_y, mouse_btn;

/*
 * Everything the mouse reported since boot, never cleared. snow_echo.py
 * finds the struct by its symbol and reads it from the emulated memory.
 */
struct adb_echo_mouse {
	int32_t x, y;           /* sums of all REL_X and REL_Y values */
	int32_t drag_x, drag_y; /* the same, only while the button is down */
	uint32_t reports;       /* input frames (events with sync): one per ADB report */
	uint32_t presses, releases;
	uint32_t max_step;      /* largest |value| of one REL event */
	uint32_t burst_cyc;     /* k_cycle_get_32() of the first report after 200 ms of rest */
	uint32_t last_cyc;      /* k_cycle_get_32() of the last report */
	uint32_t burst_reports; /* reports since burst_cyc, that one included */
	uint32_t btn;           /* 1 while the button is down */
};
struct adb_echo_mouse adb_echo_mouse;

static void mouse_cb(struct input_event *evt, void *user_data)
{
	struct adb_echo_mouse *m = &adb_echo_mouse;

	ARG_UNUSED(user_data);
	if (evt->type == INPUT_EV_REL && (evt->code == INPUT_REL_X || evt->code == INPUT_REL_Y)) {
		uint32_t step = evt->value < 0 ? -evt->value : evt->value;

		if (evt->code == INPUT_REL_X) {
			mouse_x += evt->value;
			m->x += evt->value;
			m->drag_x += m->btn ? evt->value : 0;
		} else {
			mouse_y += evt->value;
			m->y += evt->value;
			m->drag_y += m->btn ? evt->value : 0;
		}
		m->max_step = MAX(m->max_step, step);
	} else if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_LEFT) {
		mouse_btn = evt->value;
		m->btn = evt->value != 0;
		if (evt->value) {
			m->presses++;
		} else {
			m->releases++;
		}
	}
	if (evt->sync) {
		uint32_t now = k_cycle_get_32();

		if (m->reports == 0U || now - m->last_cyc > sys_clock_hw_cycles_per_sec() / 5U) {
			m->burst_cyc = now;
			m->burst_reports = 0U;
		}
		m->last_cyc = now;
		m->burst_reports++;
		m->reports++;
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(adb_mouse)), mouse_cb, NULL);

int main(void)
{
	const struct device *bus = DEVICE_DT_GET(DT_NODELABEL(adb));
	struct adb_device_info info;

	printk("ADB echo on %s\n", CONFIG_BOARD);
	/* boot-time enumeration runs from the system work queue */
	k_sleep(K_MSEC(300));
	for (uint8_t a = 1; a < ADB_NUM_ADDR; a++) {
		if (adb_get_device_info(bus, a, &info) == 0) {
			printk("ADB device at %u, handler %u\n", a, info.handler_id);
		}
	}
	printk("Keyboard %s. %s - type something:\n", device_is_ready(kbd) ? "ready" : "NOT ready",
	       ECHO_MARKER);
	for (;;) {
		k_sleep(K_SECONDS(5));
		if (mouse_x || mouse_y || mouse_btn) {
			printk("[mouse %d,%d btn %d]", mouse_x, mouse_y, mouse_btn);
			mouse_x = mouse_y = 0;
		}
	}
	return 0;
}
