/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ADB keycodes (Apple Standard M0116 / Extended M0115 keyboards; Inside
 * Macintosh V ch. 20 key code figures; Guide to the Macintosh Family
 * Hardware 2nd ed. ch. 8) -> Zephyr INPUT_KEY_* codes, and a US keymap to
 * ASCII for a console.
 */

#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/input/input_adb.h>
#include <zephyr/sys/util.h>

#ifndef INPUT_KEY_102ND
#define INPUT_KEY_102ND 86 /* ISO extra key left of Z (Linux value) */
#endif

static const uint16_t adb_to_input[128] = {
	[0x00] = INPUT_KEY_A,
	[0x01] = INPUT_KEY_S,
	[0x02] = INPUT_KEY_D,
	[0x03] = INPUT_KEY_F,
	[0x04] = INPUT_KEY_H,
	[0x05] = INPUT_KEY_G,
	[0x06] = INPUT_KEY_Z,
	[0x07] = INPUT_KEY_X,
	[0x08] = INPUT_KEY_C,
	[0x09] = INPUT_KEY_V,
	[0x0A] = INPUT_KEY_102ND,
	[0x0B] = INPUT_KEY_B,
	[0x0C] = INPUT_KEY_Q,
	[0x0D] = INPUT_KEY_W,
	[0x0E] = INPUT_KEY_E,
	[0x0F] = INPUT_KEY_R,
	[0x10] = INPUT_KEY_Y,
	[0x11] = INPUT_KEY_T,
	[0x12] = INPUT_KEY_1,
	[0x13] = INPUT_KEY_2,
	[0x14] = INPUT_KEY_3,
	[0x15] = INPUT_KEY_4,
	[0x16] = INPUT_KEY_6,
	[0x17] = INPUT_KEY_5,
	[0x18] = INPUT_KEY_EQUAL,
	[0x19] = INPUT_KEY_9,
	[0x1A] = INPUT_KEY_7,
	[0x1B] = INPUT_KEY_MINUS,
	[0x1C] = INPUT_KEY_8,
	[0x1D] = INPUT_KEY_0,
	[0x1E] = INPUT_KEY_RIGHTBRACE,
	[0x1F] = INPUT_KEY_O,
	[0x20] = INPUT_KEY_U,
	[0x21] = INPUT_KEY_LEFTBRACE,
	[0x22] = INPUT_KEY_I,
	[0x23] = INPUT_KEY_P,
	[0x24] = INPUT_KEY_ENTER, /* Return */
	[0x25] = INPUT_KEY_L,
	[0x26] = INPUT_KEY_J,
	[0x27] = INPUT_KEY_APOSTROPHE,
	[0x28] = INPUT_KEY_K,
	[0x29] = INPUT_KEY_SEMICOLON,
	[0x2A] = INPUT_KEY_BACKSLASH,
	[0x2B] = INPUT_KEY_COMMA,
	[0x2C] = INPUT_KEY_SLASH,
	[0x2D] = INPUT_KEY_N,
	[0x2E] = INPUT_KEY_M,
	[0x2F] = INPUT_KEY_DOT,
	[0x30] = INPUT_KEY_TAB,
	[0x31] = INPUT_KEY_SPACE,
	[0x32] = INPUT_KEY_GRAVE,
	[0x33] = INPUT_KEY_BACKSPACE, /* Delete */
	[0x35] = INPUT_KEY_ESC,
	[0x36] = INPUT_KEY_LEFTCTRL,
	[0x37] = INPUT_KEY_LEFTMETA, /* Command */
	[0x38] = INPUT_KEY_LEFTSHIFT,
	[0x39] = INPUT_KEY_CAPSLOCK,
	[0x3A] = INPUT_KEY_LEFTALT, /* Option */
	[0x3B] = INPUT_KEY_LEFT,
	[0x3C] = INPUT_KEY_RIGHT,
	[0x3D] = INPUT_KEY_DOWN,
	[0x3E] = INPUT_KEY_UP,
	[0x41] = INPUT_KEY_KPDOT,
	[0x43] = INPUT_KEY_KPASTERISK,
	[0x45] = INPUT_KEY_KPPLUS,
	[0x47] = INPUT_KEY_NUMLOCK, /* keypad Clear */
	[0x4B] = INPUT_KEY_KPSLASH,
	[0x4C] = INPUT_KEY_KPENTER,
	[0x4E] = INPUT_KEY_KPMINUS,
	[0x51] = INPUT_KEY_KPEQUAL,
	[0x52] = INPUT_KEY_KP0,
	[0x53] = INPUT_KEY_KP1,
	[0x54] = INPUT_KEY_KP2,
	[0x55] = INPUT_KEY_KP3,
	[0x56] = INPUT_KEY_KP4,
	[0x57] = INPUT_KEY_KP5,
	[0x58] = INPUT_KEY_KP6,
	[0x59] = INPUT_KEY_KP7,
	[0x5B] = INPUT_KEY_KP8,
	[0x5C] = INPUT_KEY_KP9,
	[0x60] = INPUT_KEY_F5,
	[0x61] = INPUT_KEY_F6,
	[0x62] = INPUT_KEY_F7,
	[0x63] = INPUT_KEY_F3,
	[0x64] = INPUT_KEY_F8,
	[0x65] = INPUT_KEY_F9,
	[0x67] = INPUT_KEY_F11,
	[0x69] = INPUT_KEY_F13, /* Print Screen position */
	[0x6B] = INPUT_KEY_F14, /* Scroll Lock position */
	[0x6D] = INPUT_KEY_F10,
	[0x6F] = INPUT_KEY_F12,
	[0x71] = INPUT_KEY_F15, /* Pause position */
	[0x72] = INPUT_KEY_INSERT, /* Help */
	[0x73] = INPUT_KEY_HOME,
	[0x74] = INPUT_KEY_PAGEUP,
	[0x75] = INPUT_KEY_DELETE, /* forward delete */
	[0x76] = INPUT_KEY_F4,
	[0x77] = INPUT_KEY_END,
	[0x78] = INPUT_KEY_F2,
	[0x79] = INPUT_KEY_PAGEDOWN,
	[0x7A] = INPUT_KEY_F1,
	[0x7B] = INPUT_KEY_RIGHTSHIFT,
	[0x7C] = INPUT_KEY_RIGHTALT,
	[0x7D] = INPUT_KEY_RIGHTCTRL,
	[0x7F] = INPUT_KEY_POWER,
};

uint16_t adb_keycode_to_input(uint8_t adb_keycode)
{
	return adb_to_input[adb_keycode & 0x7F];
}

/* held-key bits in mac_keymap_state.held */
#define H_LSHIFT BIT(0)
#define H_RSHIFT BIT(1)
#define H_LCTRL  BIT(2)
#define H_RCTRL  BIT(3)
#define H_LALT   BIT(4)
#define H_RALT   BIT(5)
#define H_LMETA  BIT(6)
#define H_RMETA  BIT(7)

bool mac_keymap_update(struct mac_keymap_state *st, uint16_t code, int32_t value)
{
	uint8_t bit;

	switch (code) {
	case INPUT_KEY_LEFTSHIFT: bit = H_LSHIFT; break;
	case INPUT_KEY_RIGHTSHIFT: bit = H_RSHIFT; break;
	case INPUT_KEY_LEFTCTRL: bit = H_LCTRL; break;
	case INPUT_KEY_RIGHTCTRL: bit = H_RCTRL; break;
	case INPUT_KEY_LEFTALT: bit = H_LALT; break;
	case INPUT_KEY_RIGHTALT: bit = H_RALT; break;
	case INPUT_KEY_LEFTMETA: bit = H_LMETA; break;
	case INPUT_KEY_RIGHTMETA: bit = H_RMETA; break;
	case INPUT_KEY_CAPSLOCK:
		if (IS_ENABLED(CONFIG_INPUT_ADB_KBD_CAPSLOCK_PULSE)) {
			if (value) {
				st->mods ^= MAC_MOD_CAPS;
			}
		} else if (value) {
			st->mods |= MAC_MOD_CAPS;
		} else {
			st->mods &= (uint8_t)~MAC_MOD_CAPS;
		}
		return true;
	default:
		return false;
	}

	if (value) {
		st->held |= bit;
	} else {
		st->held &= (uint8_t)~bit;
	}
	st->mods &= MAC_MOD_CAPS;
	if (st->held & (H_LSHIFT | H_RSHIFT)) {
		st->mods |= MAC_MOD_SHIFT;
	}
	if (st->held & (H_LCTRL | H_RCTRL)) {
		st->mods |= MAC_MOD_CONTROL;
	}
	if (st->held & (H_LALT | H_RALT)) {
		st->mods |= MAC_MOD_OPTION;
	}
	if (st->held & (H_LMETA | H_RMETA)) {
		st->mods |= MAC_MOD_COMMAND;
	}
	return true;
}

struct kmap {
	uint16_t code;
	char normal;
	char shifted;
};

/* US layout, printable keys */
static const struct kmap us_map[] = {
	{INPUT_KEY_1, '1', '!'}, {INPUT_KEY_2, '2', '@'}, {INPUT_KEY_3, '3', '#'},
	{INPUT_KEY_4, '4', '$'}, {INPUT_KEY_5, '5', '%'}, {INPUT_KEY_6, '6', '^'},
	{INPUT_KEY_7, '7', '&'}, {INPUT_KEY_8, '8', '*'}, {INPUT_KEY_9, '9', '('},
	{INPUT_KEY_0, '0', ')'}, {INPUT_KEY_MINUS, '-', '_'}, {INPUT_KEY_EQUAL, '=', '+'},
	{INPUT_KEY_LEFTBRACE, '[', '{'}, {INPUT_KEY_RIGHTBRACE, ']', '}'},
	{INPUT_KEY_BACKSLASH, '\\', '|'}, {INPUT_KEY_SEMICOLON, ';', ':'},
	{INPUT_KEY_APOSTROPHE, '\'', '"'}, {INPUT_KEY_GRAVE, '`', '~'},
	{INPUT_KEY_COMMA, ',', '<'}, {INPUT_KEY_DOT, '.', '>'}, {INPUT_KEY_SLASH, '/', '?'},
	{INPUT_KEY_SPACE, ' ', ' '}, {INPUT_KEY_102ND, '<', '>'},
	{INPUT_KEY_TAB, '\t', '\t'}, {INPUT_KEY_ENTER, '\r', '\r'},
	{INPUT_KEY_KPENTER, '\r', '\r'}, {INPUT_KEY_BACKSPACE, 0x08, 0x08},
	{INPUT_KEY_DELETE, 0x7F, 0x7F}, {INPUT_KEY_ESC, 0x1B, 0x1B},
	{INPUT_KEY_KP0, '0', '0'}, {INPUT_KEY_KP1, '1', '1'}, {INPUT_KEY_KP2, '2', '2'},
	{INPUT_KEY_KP3, '3', '3'}, {INPUT_KEY_KP4, '4', '4'}, {INPUT_KEY_KP5, '5', '5'},
	{INPUT_KEY_KP6, '6', '6'}, {INPUT_KEY_KP7, '7', '7'}, {INPUT_KEY_KP8, '8', '8'},
	{INPUT_KEY_KP9, '9', '9'}, {INPUT_KEY_KPDOT, '.', '.'},
	{INPUT_KEY_KPASTERISK, '*', '*'}, {INPUT_KEY_KPPLUS, '+', '+'},
	{INPUT_KEY_KPMINUS, '-', '-'}, {INPUT_KEY_KPSLASH, '/', '/'},
	{INPUT_KEY_KPEQUAL, '=', '='},
};

/* INPUT_KEY_A..Z are not contiguous: map them explicitly */
static const uint16_t letters[26] = {
	INPUT_KEY_A, INPUT_KEY_B, INPUT_KEY_C, INPUT_KEY_D, INPUT_KEY_E, INPUT_KEY_F,
	INPUT_KEY_G, INPUT_KEY_H, INPUT_KEY_I, INPUT_KEY_J, INPUT_KEY_K, INPUT_KEY_L,
	INPUT_KEY_M, INPUT_KEY_N, INPUT_KEY_O, INPUT_KEY_P, INPUT_KEY_Q, INPUT_KEY_R,
	INPUT_KEY_S, INPUT_KEY_T, INPUT_KEY_U, INPUT_KEY_V, INPUT_KEY_W, INPUT_KEY_X,
	INPUT_KEY_Y, INPUT_KEY_Z,
};

static int32_t special_key(uint16_t code)
{
	switch (code) {
	case INPUT_KEY_UP: return MAC_KEY_UP;
	case INPUT_KEY_DOWN: return MAC_KEY_DOWN;
	case INPUT_KEY_LEFT: return MAC_KEY_LEFT;
	case INPUT_KEY_RIGHT: return MAC_KEY_RIGHT;
	case INPUT_KEY_HOME: return MAC_KEY_HOME;
	case INPUT_KEY_END: return MAC_KEY_END;
	case INPUT_KEY_PAGEUP: return MAC_KEY_PGUP;
	case INPUT_KEY_PAGEDOWN: return MAC_KEY_PGDN;
	case INPUT_KEY_INSERT: return MAC_KEY_HELP;
	case INPUT_KEY_NUMLOCK: return MAC_KEY_CLEAR;
	case INPUT_KEY_POWER: return MAC_KEY_POWER;
	case INPUT_KEY_F1: return MAC_KEY_F(1);
	case INPUT_KEY_F2: return MAC_KEY_F(2);
	case INPUT_KEY_F3: return MAC_KEY_F(3);
	case INPUT_KEY_F4: return MAC_KEY_F(4);
	case INPUT_KEY_F5: return MAC_KEY_F(5);
	case INPUT_KEY_F6: return MAC_KEY_F(6);
	case INPUT_KEY_F7: return MAC_KEY_F(7);
	case INPUT_KEY_F8: return MAC_KEY_F(8);
	case INPUT_KEY_F9: return MAC_KEY_F(9);
	case INPUT_KEY_F10: return MAC_KEY_F(10);
	case INPUT_KEY_F11: return MAC_KEY_F(11);
	case INPUT_KEY_F12: return MAC_KEY_F(12);
	case INPUT_KEY_F13: return MAC_KEY_F(13);
	case INPUT_KEY_F14: return MAC_KEY_F(14);
	case INPUT_KEY_F15: return MAC_KEY_F(15);
	default: return -1;
	}
}

bool mac_keymap_is_cancel(const struct mac_keymap_state *st, uint16_t code)
{
	return ((st->mods & MAC_MOD_COMMAND) && code == INPUT_KEY_DOT) ||
	       ((st->mods & MAC_MOD_CONTROL) && code == INPUT_KEY_C);
}

int32_t mac_keymap_translate(const struct mac_keymap_state *st, uint16_t code)
{
	bool shift = (st->mods & MAC_MOD_SHIFT) != 0U;
	int32_t flags = 0;
	int32_t ch = -1;

	if (st->mods & MAC_MOD_COMMAND) {
		flags |= MAC_KEYMAP_CMD;
	}
	if (st->mods & MAC_MOD_OPTION) {
		flags |= MAC_KEYMAP_OPT;
	}
	if (mac_keymap_is_cancel(st, code)) {
		flags |= MAC_KEYMAP_CANCEL;
	}

	for (int i = 0; i < 26; i++) {
		if (letters[i] == code) {
			bool upper = shift != ((st->mods & MAC_MOD_CAPS) != 0U);

			ch = (upper ? 'A' : 'a') + i;
			if ((st->mods & MAC_MOD_CONTROL) && !(st->mods & MAC_MOD_COMMAND)) {
				ch = i + 1; /* Control-A = 0x01 ... Control-C = 0x03 */
			}
			return ch | flags;
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(us_map); i++) {
		if (us_map[i].code == code) {
			ch = (uint8_t)(shift ? us_map[i].shifted : us_map[i].normal);
			break;
		}
	}
	if (ch >= 0 && (st->mods & MAC_MOD_CONTROL) && !(st->mods & MAC_MOD_COMMAND)) {
		switch (code) {
		case INPUT_KEY_2: case INPUT_KEY_SPACE: ch = 0x00; break;
		case INPUT_KEY_LEFTBRACE: ch = 0x1B; break;
		case INPUT_KEY_BACKSLASH: ch = 0x1C; break;
		case INPUT_KEY_RIGHTBRACE: ch = 0x1D; break;
		case INPUT_KEY_6: ch = 0x1E; break;
		case INPUT_KEY_MINUS: ch = 0x1F; break;
		default: break;
		}
	}
	if (ch < 0) {
		ch = special_key(code);
	}
	return ch < 0 ? -1 : (ch | flags);
}
