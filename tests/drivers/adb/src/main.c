/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ADB host ("apple,mac-adb") + ADB keyboard/mouse input drivers, tested
 * against the emulated VIA + ADB transceiver ("zephyr,adb-via-emul").
 */

#include <zephyr/drivers/adb.h>
#include <zephyr/drivers/adb/adb_mac_via.h>
#include <zephyr/drivers/adb/adb_via_emul.h>
#include <zephyr/input/input.h>
#include <zephyr/input/input_adb.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <mac/via.h> /* the fake one (emul/include), same API as the board's */

static const struct device *const emul = DEVICE_DT_GET(DT_NODELABEL(adb_via));
static const struct device *const bus = DEVICE_DT_GET(DT_NODELABEL(adb));
static const struct device *const kbd = DEVICE_DT_GET(DT_NODELABEL(adb_kbd));
static const struct device *const mouse = DEVICE_DT_GET(DT_NODELABEL(adb_mouse));

/* ------------------------------------------------------ event capture -- */

#define EVQ 256

struct ev {
	const struct device *dev;
	uint8_t type;
	uint16_t code;
	int32_t value;
};

static struct ev evq[EVQ];
static volatile unsigned int ev_head, ev_tail;
static K_SEM_DEFINE(ev_sem, 0, EVQ);

static void input_cb(struct input_event *evt, void *user_data)
{
	unsigned int next = (ev_head + 1) % EVQ;

	ARG_UNUSED(user_data);
	if (next == ev_tail) {
		return; /* overflow: the test will notice missing events */
	}
	evq[ev_head] = (struct ev){ evt->dev, evt->type, evt->code, evt->value };
	ev_head = next;
	k_sem_give(&ev_sem);
}
INPUT_CALLBACK_DEFINE(NULL, input_cb, NULL);

static bool next_event(struct ev *out, k_timeout_t timeout)
{
	if (k_sem_take(&ev_sem, timeout) != 0) {
		return false;
	}
	*out = evq[ev_tail];
	ev_tail = (ev_tail + 1) % EVQ;
	return true;
}

static void drain_events(void)
{
	struct ev e;

	k_sleep(K_MSEC(60));
	while (next_event(&e, K_NO_WAIT)) {
	}
}

static void expect_event(const struct device *dev, uint8_t type, uint16_t code, int32_t value)
{
	struct ev e;

	zassert_true(next_event(&e, K_MSEC(500)), "no event (want type %u code %u value %d)",
		     type, code, value);
	zassert_equal(e.dev, dev, "wrong device for code %u", code);
	zassert_equal(e.type, type, "type %u != %u (code %u)", e.type, type, code);
	zassert_equal(e.code, code, "code %u != %u", e.code, code);
	zassert_equal(e.value, value, "value %d != %d (code %u)", e.value, value, code);
}

static void expect_key(uint16_t code, int32_t value)
{
	expect_event(kbd, INPUT_EV_KEY, code, value);
}

static void expect_no_event(k_timeout_t t)
{
	struct ev e = { 0 };

	zassert_false(next_event(&e, t), "unexpected event type %u code %u value %d", e.type,
		      e.code, e.value);
}

static void key(uint8_t adb, bool down)
{
	zassert_ok(adb_via_emul_key(emul, adb, down));
}

static bool log_contains(const struct adb_via_emul_stats *s, uint8_t cmd)
{
	uint32_t n = MIN(s->log_count, ADB_VIA_EMUL_LOG_SIZE);

	for (uint32_t i = 0; i < n; i++) {
		if (s->log[i] == cmd) {
			return true;
		}
	}
	return false;
}

/* ---------------------------------------------------------- fixtures -- */

static void *suite_setup(void)
{
	struct adb_device_info info;

	zassert_true(device_is_ready(emul));
	zassert_true(device_is_ready(bus));
	zassert_true(device_is_ready(kbd));
	zassert_true(device_is_ready(mouse));

	/* boot-time enumeration runs from the system work queue */
	for (int i = 0; i < 100; i++) {
		if (adb_get_device_info(bus, 2, &info) == 0) {
			break;
		}
		k_sleep(K_MSEC(10));
	}
	return NULL;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	adb_via_emul_set_stuck(emul, false);
	adb_via_emul_set_present(emul, 2, true);
	adb_via_emul_set_present(emul, 3, true);
	drain_events();
}

ZTEST_SUITE(adb, NULL, suite_setup, before, NULL, NULL);

/* ------------------------------------------------------------- tests -- */

/* Boot: SendReset, Talk R3 to 1..15 -> keyboard at 2 (handler 2), mouse at 3 */
ZTEST(adb, test_01_reset_and_enumeration)
{
	struct adb_device_info info;
	struct adb_via_emul_stats es;

	zassert_ok(adb_get_device_info(bus, 2, &info), "keyboard not found");
	zassert_true(info.present);
	zassert_equal(info.handler_id, 2);
	zassert_ok(adb_get_device_info(bus, 3, &info), "mouse not found");
	zassert_equal(info.handler_id, 1);
	for (uint8_t a = 1; a < 16; a++) {
		if (a != 2 && a != 3) {
			zassert_equal(adb_get_device_info(bus, a, &info), -ENODEV, "ghost at %u",
				      a);
		}
	}

	/* run it again explicitly and look at the bus traffic */
	adb_via_emul_reset_stats(emul);
	zassert_equal(adb_enumerate(bus, K_SECONDS(1)), 2);
	adb_via_emul_get_stats(emul, &es);
	zassert_equal(es.resets, 1, "resets %u", es.resets);
	zassert_true(log_contains(&es, ADB_CMD_SENDRESET));
	for (uint8_t a = 1; a < 16; a++) {
		zassert_true(log_contains(&es, ADB_CMD_TALK(a, 3)), "no Talk R3 to %u", a);
	}
	zassert_equal(es.lost_shifts, 0);
	zassert_equal(es.protocol_errors, 0);
	zassert_ok(adb_get_device_info(bus, 2, &info));
	zassert_ok(adb_get_device_info(bus, 3, &info));
}

/* Talk R0 key press -> INPUT_KEY press, key release -> release */
ZTEST(adb, test_02_key_press_release)
{
	key(0x00, true); /* A */
	expect_key(INPUT_KEY_A, 1);
	key(0x00, false);
	expect_key(INPUT_KEY_A, 0);
	key(0x24, true); /* Return */
	key(0x24, false);
	expect_key(INPUT_KEY_ENTER, 1);
	expect_key(INPUT_KEY_ENTER, 0);
	expect_no_event(K_MSEC(50));
}

/* Two key transitions delivered in one Talk R0 reply */
ZTEST(adb, test_03_two_keys_one_packet)
{
	struct adb_via_emul_stats es;
	unsigned int k;

	adb_via_emul_reset_stats(emul);
	k = irq_lock(); /* both in the queue before the next poll */
	key(0x01, true); /* S */
	key(0x02, true); /* D */
	irq_unlock(k);
	expect_key(INPUT_KEY_S, 1);
	expect_key(INPUT_KEY_D, 1);
	adb_via_emul_get_stats(emul, &es);
	zassert_equal(es.kbd_two_key_replies, 1, "two-key replies %u", es.kbd_two_key_replies);

	k = irq_lock();
	key(0x02, false);
	key(0x01, false);
	irq_unlock(k);
	expect_key(INPUT_KEY_D, 0);
	expect_key(INPUT_KEY_S, 0);
	expect_no_event(K_MSEC(50));
}

/* Modifiers, keymap to ASCII, Command-. and Control-C as cancel, Caps Lock */
ZTEST(adb, test_04_modifiers_and_keymap)
{
	struct mac_keymap_state st = { 0 };
	struct ev e;
	int32_t r;

#define FEED()                                                                                 \
	do {                                                                                   \
		zassert_true(next_event(&e, K_MSEC(500)));                                     \
		mac_keymap_update(&st, e.code, e.value);                                       \
	} while (0)

	/* Shift-A -> 'A' */
	key(0x38, true);
	FEED();
	zassert_equal(e.code, INPUT_KEY_LEFTSHIFT);
	key(0x00, true);
	zassert_true(next_event(&e, K_MSEC(500)));
	zassert_equal(e.code, INPUT_KEY_A);
	zassert_equal(mac_keymap_translate(&st, e.code), 'A');
	key(0x00, false);
	FEED();
	key(0x38, false);
	FEED();
	zassert_equal(st.mods, 0);
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_1), '1');

	/* Command-. -> cancel */
	key(0x37, true);
	FEED();
	zassert_equal(e.code, INPUT_KEY_LEFTMETA);
	key(0x2F, true);
	zassert_true(next_event(&e, K_MSEC(500)));
	zassert_equal(e.code, INPUT_KEY_DOT);
	zassert_true(mac_keymap_is_cancel(&st, e.code));
	r = mac_keymap_translate(&st, e.code);
	zassert_equal(r & MAC_KEYMAP_CHAR_MASK, '.');
	zassert_true(r & MAC_KEYMAP_CMD);
	zassert_true(r & MAC_KEYMAP_CANCEL);
	key(0x2F, false);
	FEED();
	key(0x37, false);
	FEED();

	/* Control-C -> 0x03, cancel */
	key(0x36, true);
	FEED();
	zassert_equal(e.code, INPUT_KEY_LEFTCTRL);
	key(0x08, true);
	zassert_true(next_event(&e, K_MSEC(500)));
	zassert_equal(e.code, INPUT_KEY_C);
	r = mac_keymap_translate(&st, e.code);
	zassert_equal(r & MAC_KEYMAP_CHAR_MASK, 0x03);
	zassert_true(r & MAC_KEYMAP_CANCEL);
	key(0x08, false);
	FEED();
	key(0x36, false);
	FEED();
	zassert_false(mac_keymap_is_cancel(&st, INPUT_KEY_C));
	zassert_false(mac_keymap_is_cancel(&st, INPUT_KEY_DOT));

	/* Option-x: flag + plain char */
	key(0x3A, true);
	FEED();
	zassert_equal(e.code, INPUT_KEY_LEFTALT);
	r = mac_keymap_translate(&st, INPUT_KEY_X);
	zassert_equal(r & MAC_KEYMAP_CHAR_MASK, 'x');
	zassert_true(r & MAC_KEYMAP_OPT);
	key(0x3A, false);
	FEED();

	/* Caps Lock: locking key, reported as a press/release pulse per change */
	key(0x39, true); /* locks */
	expect_key(INPUT_KEY_CAPSLOCK, 1);
	mac_keymap_update(&st, INPUT_KEY_CAPSLOCK, 1);
	expect_key(INPUT_KEY_CAPSLOCK, 0);
	mac_keymap_update(&st, INPUT_KEY_CAPSLOCK, 0);
	zassert_true(input_adb_kbd_caps_locked(kbd));
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_Q), 'Q');
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_1), '1', "caps affects letters only");
	key(0x39, false); /* unlocks */
	expect_key(INPUT_KEY_CAPSLOCK, 1);
	mac_keymap_update(&st, INPUT_KEY_CAPSLOCK, 1);
	expect_key(INPUT_KEY_CAPSLOCK, 0);
	zassert_false(input_adb_kbd_caps_locked(kbd));
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_Q), 'q');

	/* arrows / special keys */
	key(0x3E, true);
	expect_key(INPUT_KEY_UP, 1);
	key(0x3E, false);
	expect_key(INPUT_KEY_UP, 0);
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_UP), MAC_KEY_UP);
	zassert_equal(mac_keymap_translate(&st, INPUT_KEY_BACKSPACE), 0x08);
	expect_no_event(K_MSEC(50));
#undef FEED
}

/* Power key: 7F 7F down, FF FF up */
ZTEST(adb, test_05_power_key)
{
	key(0x7F, true);
	expect_key(INPUT_KEY_POWER, 1);
	key(0x7F, false);
	expect_key(INPUT_KEY_POWER, 0);
	expect_no_event(K_MSEC(50));
}

/* SRQ from the mouse while the keyboard is the autopoll target */
ZTEST(adb, test_06_mouse_srq)
{
	struct adb_mac_via_stats hs0, hs1;
	struct adb_via_emul_stats es;
	int sx = 0, sy = 0;
	bool btn = false;
	struct ev e;

	adb_mac_via_get_stats(bus, &hs0);
	adb_via_emul_reset_stats(emul);
	zassert_ok(adb_via_emul_mouse(emul, 10, -5, false));

	while ((sx != 10 || sy != -5) && next_event(&e, K_MSEC(500))) {
		zassert_equal(e.dev, mouse);
		zassert_equal(e.type, INPUT_EV_REL);
		if (e.code == INPUT_REL_X) {
			sx += e.value;
		} else if (e.code == INPUT_REL_Y) {
			sy += e.value;
		}
	}
	zassert_equal(sx, 10);
	zassert_equal(sy, -5);
	adb_mac_via_get_stats(bus, &hs1);
	zassert_true(hs1.srqs > hs0.srqs, "no SRQ seen");

	/* button + large move (split into 7-bit chunks), keyboard keeps working */
	zassert_ok(adb_via_emul_mouse(emul, 100, 0, true));
	key(0x0E, true); /* E */
	sx = 0;
	bool got_e = false;

	while ((sx != 100 || !btn || !got_e) && next_event(&e, K_MSEC(500))) {
		if (e.dev == kbd) {
			zassert_equal(e.code, INPUT_KEY_E);
			zassert_equal(e.value, 1);
			got_e = true;
		} else if (e.type == INPUT_EV_REL && e.code == INPUT_REL_X) {
			sx += e.value;
		} else if (e.type == INPUT_EV_KEY && e.code == INPUT_BTN_LEFT) {
			zassert_equal(e.value, 1);
			btn = true;
		}
	}
	zassert_equal(sx, 100);
	zassert_true(btn);
	zassert_true(got_e);
	key(0x0E, false);
	expect_key(INPUT_KEY_E, 0);
	zassert_ok(adb_via_emul_mouse(emul, 0, 0, false));
	expect_event(mouse, INPUT_EV_KEY, INPUT_BTN_LEFT, 0);

	adb_via_emul_get_stats(emul, &es);
	zassert_true(es.mouse_replies >= 3, "mouse replies %u", es.mouse_replies);
	zassert_equal(es.protocol_errors, 0);
}

/* Bus timeouts: absent address, unplugged keyboard, stuck transceiver */
ZTEST(adb, test_07_timeouts)
{
	struct adb_mac_via_stats hs0, hs1;
	uint8_t buf[8];
	size_t len;

	len = sizeof(buf);
	zassert_equal(adb_talk(bus, 5, 0, buf, &len), -ENODEV);
	zassert_equal(len, 0);

	len = sizeof(buf);
	zassert_ok(adb_talk(bus, 3, 3, buf, &len));
	zassert_equal(len, 2);
	zassert_equal(buf[0] & 0x0F, 3);
	zassert_equal(buf[1], 1);

	/* keyboard unplugged: polls time out, nothing is reported */
	adb_via_emul_set_present(emul, 2, false);
	len = sizeof(buf);
	zassert_equal(adb_talk(bus, 2, 0, buf, &len), -ENODEV);
	key(0x00, true);
	expect_no_event(K_MSEC(100));
	adb_via_emul_set_present(emul, 2, true);
	expect_key(INPUT_KEY_A, 1);
	key(0x00, false);
	expect_key(INPUT_KEY_A, 0);

	/* transceiver hangs: the host aborts and recovers */
	adb_mac_via_get_stats(bus, &hs0);
	adb_via_emul_set_stuck(emul, true);
	len = sizeof(buf);
	zassert_equal(adb_talk(bus, 3, 3, buf, &len), -ETIMEDOUT);
	adb_mac_via_get_stats(bus, &hs1);
	zassert_true(hs1.aborts > hs0.aborts);
	adb_via_emul_set_stuck(emul, false);
	k_sleep(K_MSEC(20));
	len = sizeof(buf);
	zassert_ok(adb_talk(bus, 3, 3, buf, &len));
	key(0x0B, true); /* B */
	expect_key(INPUT_KEY_B, 1);
	key(0x0B, false);
	expect_key(INPUT_KEY_B, 0);
}

/* Listen: keyboard register 2 (LEDs), register 3 address change; Flush */
ZTEST(adb, test_08_listen_flush)
{
	const uint8_t leds[2] = { 0xFF, 0xF8 };
	const uint8_t move5[2] = { 0x05, 0xFE };
	const uint8_t move3[2] = { 0x03, 0xFE };
	struct adb_via_emul_stats es;
	uint8_t buf[8];
	size_t len;

	zassert_ok(adb_listen(bus, 2, 2, leds, 2));
	k_sleep(K_MSEC(10));
	zassert_equal(adb_via_emul_kbd_reg2(emul), 0xFFF8);

	zassert_ok(adb_listen(bus, 3, 3, move5, 2));
	k_sleep(K_MSEC(10));
	zassert_equal(adb_via_emul_get_addr(emul, 3), 5);
	len = sizeof(buf);
	zassert_ok(adb_talk(bus, 5, 3, buf, &len));
	zassert_equal(buf[0] & 0x0F, 5);
	zassert_ok(adb_listen(bus, 5, 3, move3, 2));
	k_sleep(K_MSEC(10));
	zassert_equal(adb_via_emul_get_addr(emul, 3), 3);

	adb_via_emul_reset_stats(emul);
	zassert_ok(adb_flush(bus, 2));
	k_sleep(K_MSEC(10));
	adb_via_emul_get_stats(emul, &es);
	zassert_equal(es.flushes, 1);
	zassert_equal(es.listens, 0);

	zassert_equal(adb_listen(bus, 2, 2, leds, 1), -EINVAL);

	/* keyboard still fine afterwards */
	key(0x31, true);
	expect_key(INPUT_KEY_SPACE, 1);
	key(0x31, false);
	expect_key(INPUT_KEY_SPACE, 0);
}

/* Soak: many random transitions, all delivered in order, nothing stuck */
ZTEST(adb, test_09_soak)
{
	static const uint8_t keys[] = { 0x00, 0x01, 0x02, 0x03, 0x0C, 0x0D, 0x0E, 0x12,
					0x13, 0x24, 0x31, 0x33, 0x3B, 0x3C, 0x7A, 0x75 };
	bool down[ARRAY_SIZE(keys)] = { 0 };
	struct adb_mac_via_stats hs;
	struct adb_via_emul_stats es;
	const int n = 2000;
	uint32_t rnd = 0x12345678;

	for (int i = 0; i < n; i++) {
		int k;

		rnd ^= rnd << 13;
		rnd ^= rnd >> 17;
		rnd ^= rnd << 5;
		k = rnd % ARRAY_SIZE(keys);

		down[k] = !down[k];
		key(keys[k], down[k]);
		/* also stir the mouse now and then */
		if ((i % 50) == 0) {
			adb_via_emul_mouse(emul, 3, 1, false);
		}
		struct ev e;

		do {
			zassert_true(next_event(&e, K_MSEC(500)), "lost event %d", i);
		} while (e.dev == mouse);
		zassert_equal(e.code, adb_keycode_to_input(keys[k]), "event %d", i);
		zassert_equal(e.value, down[k] ? 1 : 0, "event %d", i);
	}
	for (size_t k = 0; k < ARRAY_SIZE(keys); k++) {
		if (down[k]) {
			key(keys[k], false);
		}
	}
	k_sleep(K_MSEC(200));
	zassert_equal(adb_via_emul_kbd_pending(emul), 0);
	adb_mac_via_get_stats(bus, &hs);
	adb_via_emul_get_stats(emul, &es);
	zassert_equal(hs.overruns, 0);
	zassert_equal(es.protocol_errors, 0);
	TC_PRINT("host: irq %u xfers %u reports %u refused %u noreply %u srq %u aborts %u "
		 "spurious %u\n",
		 hs.interrupts, hs.transactions, hs.reports, hs.refused, hs.no_reply, hs.srqs,
		 hs.aborts, hs.spurious);
	TC_PRINT("xcvr: cmds %u talks %u autopolls %u reports %u refused %u keepalive %u "
		 "collisions %u\n",
		 es.commands, es.talks, es.autopolls, es.reports, es.refused, es.keepalives,
		 es.dir_conflicts);
}

/* Keycode table sanity */
ZTEST(adb, test_10_keycode_table)
{
	zassert_equal(adb_keycode_to_input(0x00), INPUT_KEY_A);
	zassert_equal(adb_keycode_to_input(0x37), INPUT_KEY_LEFTMETA);
	zassert_equal(adb_keycode_to_input(0x3A), INPUT_KEY_LEFTALT);
	zassert_equal(adb_keycode_to_input(0x36), INPUT_KEY_LEFTCTRL);
	zassert_equal(adb_keycode_to_input(0x33), INPUT_KEY_BACKSPACE);
	zassert_equal(adb_keycode_to_input(0x75), INPUT_KEY_DELETE);
	zassert_equal(adb_keycode_to_input(0x7A), INPUT_KEY_F1);
	zassert_equal(adb_keycode_to_input(0x7F), INPUT_KEY_POWER);
	zassert_equal(adb_keycode_to_input(0x34), 0);
}

/*
 * The driver only uses the board's <mac/via.h> API and leaves the bits it
 * does not own alone: ACR timer bits (T1/T2 = system timer), port B RTC /
 * SCSI-mask / sound bits. Also checks the INITADB-style set-up.
 */
ZTEST(adb, test_11_via_interface)
{
	struct adb_mac_via_stats hs;
	uint8_t r0[8];
	size_t len = sizeof(r0);

	/* set-up: PB4/PB5 out, PB3 in, idle state 3, SR interrupt enabled */
	zassert_equal(mac_via_read(MAC_VIA_DDRB) & (MAC_VIA_PB_ADB_ST0 | MAC_VIA_PB_ADB_ST1 |
						    MAC_VIA_PB_ADB_INT),
		      MAC_VIA_PB_ADB_ST0 | MAC_VIA_PB_ADB_ST1);
	zassert_not_equal(mac_via_read(MAC_VIA_IER) & BIT(MAC_VIA_IRQ_SR), 0);

	/* foreign bits the driver must preserve */
	(void)mac_via_update(MAC_VIA_ACR, 0, 0x40);   /* T1 free-run (timer driver) */
	(void)mac_via_update(MAC_VIA_DDRB, 0, 0xC7);  /* RTC, SCSI mask, sound out */
	(void)mac_via_update(MAC_VIA_ORB, 0, 0xC0);   /* sound off, SCSI masked */

	key(0x00, true);
	key(0x00, false);
	expect_key(INPUT_KEY_A, 1);
	expect_key(INPUT_KEY_A, 0);
	(void)adb_talk(bus, 2, 3, r0, &len);
	zassert_ok(adb_reset(bus));
	zassert_equal(adb_enumerate(bus, K_SECONDS(1)), 2);
	k_sleep(K_MSEC(50));

	zassert_equal(mac_via_read(MAC_VIA_ACR) & 0xE0, 0x40, "ACR timer bits clobbered");
	zassert_equal(mac_via_read(MAC_VIA_DDRB) & 0xC7, 0xC7, "DDRB bits clobbered");
	zassert_equal(mac_via_read(MAC_VIA_ORB) & 0xC0, 0xC0, "ORB bits clobbered");
	/* between transactions the lines rest in state 3 (polls come and go) */
	{
		bool idle_seen = false;

		for (int i = 0; i < 200 && !idle_seen; i++) {
			idle_seen = (mac_via_read(MAC_VIA_ORB) &
				     (MAC_VIA_PB_ADB_ST0 | MAC_VIA_PB_ADB_ST1)) ==
				    (MAC_VIA_PB_ADB_ST0 | MAC_VIA_PB_ADB_ST1);
			k_usleep(500);
		}
		zassert_true(idle_seen, "ST1:ST0 never idle (3)");
	}

	/* the work was done by the IRQ_CONNECT'ed ISR (native_sim irq line 2) */
	adb_mac_via_get_stats(bus, &hs);
	zassert_true(hs.interrupts > 0);

	(void)mac_via_update(MAC_VIA_ACR, 0x40, 0);
	(void)mac_via_update(MAC_VIA_ORB, 0xC0, 0);
}
