/*
 * maccon input backend: Zephyr input subsystem key events (INPUT_EV_KEY,
 * INPUT_KEY_* codes, value 1 = press, 0 = release) -> struct mc_key.
 *
 * Expected from the ADB keyboard driver:
 *   Command  -> INPUT_KEY_LEFTMETA / RIGHTMETA   (maccon "Cmd")
 *   Option   -> INPUT_KEY_LEFTALT / RIGHTALT     (ignored for characters)
 *   Control  -> INPUT_KEY_LEFTCTRL / RIGHTCTRL
 *   Shift    -> INPUT_KEY_LEFTSHIFT / RIGHTSHIFT
 *   Caps Lock-> INPUT_KEY_CAPSLOCK, value = lock state (ADB reports the
 *               key "down" while locked)
 *   Delete   -> INPUT_KEY_BACKSPACE, Return -> INPUT_KEY_ENTER,
 *   arrows, Esc, keypad, F-keys, Home/End/PageUp/PageDown as usual.
 * US layout. ADB keyboards do not repeat, so auto-repeat is done here.
 */
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <maccon/maccon.h>

/* [code] = {unshifted, shifted} */
static const char keymap[][2] = {
	[INPUT_KEY_1] = {'1', '!'}, [INPUT_KEY_2] = {'2', '@'}, [INPUT_KEY_3] = {'3', '#'},
	[INPUT_KEY_4] = {'4', '$'}, [INPUT_KEY_5] = {'5', '%'}, [INPUT_KEY_6] = {'6', '^'},
	[INPUT_KEY_7] = {'7', '&'}, [INPUT_KEY_8] = {'8', '*'}, [INPUT_KEY_9] = {'9', '('},
	[INPUT_KEY_0] = {'0', ')'}, [INPUT_KEY_MINUS] = {'-', '_'},
	[INPUT_KEY_EQUAL] = {'=', '+'}, [INPUT_KEY_BACKSPACE] = {0x7f, 0x7f},
	[INPUT_KEY_TAB] = {'\t', '\t'},
	[INPUT_KEY_Q] = {'q', 'Q'}, [INPUT_KEY_W] = {'w', 'W'}, [INPUT_KEY_E] = {'e', 'E'},
	[INPUT_KEY_R] = {'r', 'R'}, [INPUT_KEY_T] = {'t', 'T'}, [INPUT_KEY_Y] = {'y', 'Y'},
	[INPUT_KEY_U] = {'u', 'U'}, [INPUT_KEY_I] = {'i', 'I'}, [INPUT_KEY_O] = {'o', 'O'},
	[INPUT_KEY_P] = {'p', 'P'}, [INPUT_KEY_LEFTBRACE] = {'[', '{'},
	[INPUT_KEY_RIGHTBRACE] = {']', '}'}, [INPUT_KEY_ENTER] = {'\r', '\r'},
	[INPUT_KEY_A] = {'a', 'A'}, [INPUT_KEY_S] = {'s', 'S'}, [INPUT_KEY_D] = {'d', 'D'},
	[INPUT_KEY_F] = {'f', 'F'}, [INPUT_KEY_G] = {'g', 'G'}, [INPUT_KEY_H] = {'h', 'H'},
	[INPUT_KEY_J] = {'j', 'J'}, [INPUT_KEY_K] = {'k', 'K'}, [INPUT_KEY_L] = {'l', 'L'},
	[INPUT_KEY_SEMICOLON] = {';', ':'}, [INPUT_KEY_APOSTROPHE] = {'\'', '"'},
	[INPUT_KEY_GRAVE] = {'`', '~'}, [INPUT_KEY_BACKSLASH] = {'\\', '|'},
	[INPUT_KEY_Z] = {'z', 'Z'}, [INPUT_KEY_X] = {'x', 'X'}, [INPUT_KEY_C] = {'c', 'C'},
	[INPUT_KEY_V] = {'v', 'V'}, [INPUT_KEY_B] = {'b', 'B'}, [INPUT_KEY_N] = {'n', 'N'},
	[INPUT_KEY_M] = {'m', 'M'}, [INPUT_KEY_COMMA] = {',', '<'}, [INPUT_KEY_DOT] = {'.', '>'},
	[INPUT_KEY_SLASH] = {'/', '?'}, [INPUT_KEY_KPASTERISK] = {'*', '*'},
	[INPUT_KEY_SPACE] = {' ', ' '}, [INPUT_KEY_ESC] = {0x1b, 0x1b},
	[INPUT_KEY_KP7] = {'7', '7'}, [INPUT_KEY_KP8] = {'8', '8'}, [INPUT_KEY_KP9] = {'9', '9'},
	[INPUT_KEY_KPMINUS] = {'-', '-'}, [INPUT_KEY_KP4] = {'4', '4'},
	[INPUT_KEY_KP5] = {'5', '5'}, [INPUT_KEY_KP6] = {'6', '6'}, [INPUT_KEY_KPPLUS] = {'+', '+'},
	[INPUT_KEY_KP1] = {'1', '1'}, [INPUT_KEY_KP2] = {'2', '2'}, [INPUT_KEY_KP3] = {'3', '3'},
	[INPUT_KEY_KP0] = {'0', '0'}, [INPUT_KEY_KPDOT] = {'.', '.'},
};

#define MOD_LSHIFT 0x01
#define MOD_RSHIFT 0x02
#define MOD_LCTRL  0x04
#define MOD_RCTRL  0x08
#define MOD_LCMD   0x10
#define MOD_RCMD   0x20
#define MOD_LOPT   0x40
#define MOD_ROPT   0x80

static uint8_t held;
static bool caps;
static uint16_t repeat_code; /* INPUT_KEY_* being repeated, 0 = none */
static struct mc_key repeat_key;
static int64_t repeat_until; /* safety stop, see kbd_cb() */
static void (*volatile key_sink)(struct mc_key k); /* maccon_kbd_redirect() */

static void push_key(struct mc_key k)
{
	void (*sink)(struct mc_key k) = key_sink;

	if (sink) {
		sink(k);
	} else {
		maccon_key_push(k);
	}
}

void maccon_kbd_redirect(void (*sink)(struct mc_key k))
{
	repeat_code = 0;
	key_sink = sink;
}

static uint8_t mod_bit(uint16_t code)
{
	switch (code) {
	case INPUT_KEY_LEFTSHIFT: return MOD_LSHIFT;
	case INPUT_KEY_RIGHTSHIFT: return MOD_RSHIFT;
	case INPUT_KEY_LEFTCTRL: return MOD_LCTRL;
	case INPUT_KEY_RIGHTCTRL: return MOD_RCTRL;
	case INPUT_KEY_LEFTMETA: return MOD_LCMD;
	case INPUT_KEY_RIGHTMETA: return MOD_RCMD;
	case INPUT_KEY_LEFTALT: return MOD_LOPT;
	case INPUT_KEY_RIGHTALT: return MOD_ROPT;
	default: return 0;
	}
}

static uint8_t mods(void)
{
	uint8_t m = 0;

	if (held & (MOD_LSHIFT | MOD_RSHIFT)) {
		m |= MC_MOD_SHIFT;
	}
	if (held & (MOD_LCTRL | MOD_RCTRL)) {
		m |= MC_MOD_CTRL;
	}
	if (held & (MOD_LCMD | MOD_RCMD)) {
		m |= MC_MOD_CMD;
	}
	if (held & (MOD_LOPT | MOD_ROPT)) {
		m |= MC_MOD_OPT;
	}
	return m;
}

/* Translate a key press; returns false if it produces nothing. */
static bool translate(uint16_t code, struct mc_key *k)
{
	uint8_t m = mods();
	uint16_t c = 0;

	switch (code) {
	case INPUT_KEY_UP: c = MC_KEY_UP; break;
	case INPUT_KEY_DOWN: c = MC_KEY_DOWN; break;
	case INPUT_KEY_LEFT: c = MC_KEY_LEFT; break;
	case INPUT_KEY_RIGHT: c = MC_KEY_RIGHT; break;
	case INPUT_KEY_HOME: c = MC_KEY_HOME; break;
	case INPUT_KEY_END: c = MC_KEY_END; break;
	case INPUT_KEY_PAGEUP: c = MC_KEY_PGUP; break;
	case INPUT_KEY_PAGEDOWN: c = MC_KEY_PGDN; break;
	case INPUT_KEY_DELETE: c = MC_KEY_DEL; break;
	case INPUT_KEY_INSERT: c = MC_KEY_INS; break;
	case INPUT_KEY_KPENTER: c = '\r'; break;
	default:
		if (code >= INPUT_KEY_F1 && code <= INPUT_KEY_F10) {
			c = (uint16_t)(MC_KEY_F1 + (code - INPUT_KEY_F1));
		} else if (code == INPUT_KEY_F11 || code == INPUT_KEY_F12) {
			c = (uint16_t)(MC_KEY_F1 + 10 + (code == INPUT_KEY_F12));
		} else if (code < ARRAY_SIZE(keymap) && keymap[code][0]) {
			char lo = keymap[code][0];
			bool shift = (m & MC_MOD_SHIFT) != 0;

			if (lo >= 'a' && lo <= 'z' && caps) {
				shift = !shift;
			}
			if (m & MC_MOD_CMD) {
				c = (uint8_t)lo; /* Cmd-x: unshifted key */
			} else if ((m & MC_MOD_CTRL) && lo >= 'a' && lo <= 'z') {
				c = (uint16_t)MC_CTRL(lo);
			} else {
				c = (uint8_t)keymap[code][shift ? 1 : 0];
			}
		}
		break;
	}
	if (!c) {
		return false;
	}
	k->code = c;
	k->mods = m;
	return true;
}

static void repeat_fn(struct k_timer *t)
{
	if (repeat_code == 0) {
		return;
	}
	if (k_uptime_get() > repeat_until) {
		/* A lost key-up must not repeat forever. */
		repeat_code = 0;
		k_timer_stop(t);
		return;
	}
	push_key(repeat_key);
}

static K_TIMER_DEFINE(repeat_timer, repeat_fn, NULL);

static void kbd_cb(struct input_event *evt, void *user_data)
{
	uint8_t mb;
	struct mc_key k;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	if (IS_ENABLED(CONFIG_MACCON_SHELL) && !maccon_active() && !key_sink) {
		/* the shell owns the keyboard; keep the modifier state only */
		if (!mod_bit(evt->code)) {
			return;
		}
	}
	mb = mod_bit(evt->code);
	if (mb) {
		if (evt->value) {
			held |= mb;
		} else {
			held &= (uint8_t)~mb;
		}
		return;
	}
	if (evt->code == INPUT_KEY_CAPSLOCK) {
		caps = evt->value != 0;
		return;
	}
	if (!evt->value) {
		if (evt->code == repeat_code) {
			repeat_code = 0;
			k_timer_stop(&repeat_timer);
		}
		return;
	}
	if (!translate(evt->code, &k)) {
		return;
	}
	push_key(k);
	/*
	 * Software auto-repeat (ADB keyboards do not repeat). Never for
	 * Return or Command chords: one lost or late key-up would send lines
	 * or commands over and over. Other keys stop repeating after
	 * MACCON_KBD_REPEAT_MAX_MS even if the key-up never arrives.
	 */
	if (CONFIG_MACCON_KBD_REPEAT_DELAY > 0 && !(k.mods & MC_MOD_CMD) && k.code != '\r' &&
	    k.code != '\n') {
		repeat_code = evt->code;
		repeat_key = k;
		repeat_until = k_uptime_get() + CONFIG_MACCON_KBD_REPEAT_MAX_MS;
		k_timer_start(&repeat_timer, K_MSEC(CONFIG_MACCON_KBD_REPEAT_DELAY),
			      K_MSEC(CONFIG_MACCON_KBD_REPEAT_RATE));
	}
}

INPUT_CALLBACK_DEFINE(NULL, kbd_cb, NULL);

int maccon_input_kbd_init(void)
{
	held = 0;
	caps = false;
	repeat_code = 0;
	return 0;
}
