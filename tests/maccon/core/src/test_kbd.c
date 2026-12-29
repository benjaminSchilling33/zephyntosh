#include <zephyr/ztest.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <maccon/maccon.h>

extern struct k_msgq maccon_keyq;

static void press(uint16_t code, int v)
{
	input_report_key(NULL, code, v, true, K_FOREVER);
}

static void tap(uint16_t code)
{
	press(code, 1);
	press(code, 0);
}

static struct mc_key get(void)
{
	struct mc_key k = {0};

	zassert_ok(k_msgq_get(&maccon_keyq, &k, K_NO_WAIT), "no key queued");
	return k;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	maccon_input_kbd_init();
	k_msgq_purge(&maccon_keyq);
}

ZTEST(kbd, test_letters_shift_caps)
{
	struct mc_key k;

	tap(INPUT_KEY_A);
	k = get();
	zassert_equal(k.code, 'a');
	press(INPUT_KEY_LEFTSHIFT, 1);
	tap(INPUT_KEY_A);
	tap(INPUT_KEY_1);
	press(INPUT_KEY_LEFTSHIFT, 0);
	zassert_equal(get().code, 'A');
	zassert_equal(get().code, '!');
	press(INPUT_KEY_CAPSLOCK, 1); /* ADB: down while locked */
	tap(INPUT_KEY_B);
	tap(INPUT_KEY_2);
	press(INPUT_KEY_CAPSLOCK, 0);
	zassert_equal(get().code, 'B');
	zassert_equal(get().code, '2');
	tap(INPUT_KEY_BACKSPACE);
	tap(INPUT_KEY_ENTER);
	zassert_equal(get().code, 0x7f);
	zassert_equal(get().code, '\r');
}

ZTEST(kbd, test_ctrl_cmd)
{
	struct mc_key k;

	press(INPUT_KEY_LEFTCTRL, 1);
	tap(INPUT_KEY_C);
	press(INPUT_KEY_LEFTCTRL, 0);
	k = get();
	zassert_equal(k.code, 3);
	press(INPUT_KEY_LEFTMETA, 1);
	tap(INPUT_KEY_DOT);
	tap(INPUT_KEY_UP);
	press(INPUT_KEY_LEFTMETA, 0);
	k = get();
	zassert_equal(k.code, '.');
	zassert_equal(k.mods, MC_MOD_CMD);
	k = get();
	zassert_equal(k.code, MC_KEY_UP);
	zassert_equal(k.mods, MC_MOD_CMD);
	tap(INPUT_KEY_PAGEDOWN);
	zassert_equal(get().code, MC_KEY_PGDN);
}

ZTEST(kbd, test_autorepeat)
{
	int n = 0;
	struct mc_key k;

	press(INPUT_KEY_X, 1);
	k_msleep(100 + 3 * 20 + 10); /* delay 100 ms, rate 20 ms (prj.conf) */
	press(INPUT_KEY_X, 0);
	while (k_msgq_get(&maccon_keyq, &k, K_NO_WAIT) == 0) {
		zassert_equal(k.code, 'x');
		n++;
	}
	zassert_true(n >= 3 && n <= 6, "got %d", n);
	k_msleep(60);
	zassert_equal(k_msgq_num_used_get(&maccon_keyq), 0, "repeat stopped");
}

ZTEST(kbd, test_no_repeat_for_return)
{
	struct mc_key k;

	press(INPUT_KEY_ENTER, 1);
	k_msleep(100 + 5 * 20);
	zassert_equal(k_msgq_get(&maccon_keyq, &k, K_NO_WAIT), 0);
	zassert_equal(k.code, '\r');
	zassert_equal(k_msgq_num_used_get(&maccon_keyq), 0, "Return must not repeat");
	press(INPUT_KEY_ENTER, 0);
}

ZTEST(kbd, test_repeat_safety_stop)
{
	struct mc_key k;

	/* key-up "lost": the repeat stops by itself (REPEAT_MAX_MS, prj.conf) */
	press(INPUT_KEY_Y, 1);
	k_msleep(CONFIG_MACCON_KBD_REPEAT_MAX_MS + 200);
	while (k_msgq_get(&maccon_keyq, &k, K_NO_WAIT) == 0) {
	}
	k_msleep(100);
	zassert_equal(k_msgq_num_used_get(&maccon_keyq), 0, "repeat must stop");
	press(INPUT_KEY_Y, 0);
}

ZTEST_SUITE(kbd, NULL, NULL, before, NULL, NULL);
