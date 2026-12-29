/*
 * maccon key events (input abstraction).
 *
 * Every input backend (UART byte stream with VT100 escapes, Zephyr input
 * subsystem / ADB keyboard) produces `struct mc_key`:
 *   code 0x01..0x7F  ASCII as typed, including control codes: Ctrl-A = 0x01,
 *                    Ctrl-C = 0x03, Backspace = 0x08 or 0x7F, Return = 0x0D,
 *                    Esc = 0x1B. Letters keep their shifted case.
 *   code >= 0x100    special keys below.
 *   mods             modifier bits held at the time of the key press.
 * Cmd (Apple/Command key; Alt/Meta on a PC terminal) combinations are
 * delivered as code = unshifted ASCII key + MC_MOD_CMD, e.g. Cmd-. is
 * {'.', MC_MOD_CMD}.
 */
#ifndef MACCON_KEYS_H_
#define MACCON_KEYS_H_

#include <stdint.h>

enum {
	MC_KEY_UP = 0x100,
	MC_KEY_DOWN,
	MC_KEY_LEFT,
	MC_KEY_RIGHT,
	MC_KEY_HOME,
	MC_KEY_END,
	MC_KEY_PGUP,
	MC_KEY_PGDN,
	MC_KEY_DEL, /* forward delete */
	MC_KEY_INS,
	MC_KEY_F1,  /* F1..F12 consecutive */
};

#define MC_MOD_SHIFT 0x01u
#define MC_MOD_CTRL  0x02u
#define MC_MOD_CMD   0x04u /* Command / Alt / Meta */
#define MC_MOD_OPT   0x08u /* Option (Mac); reserved */

#define MC_CTRL(c) ((c) & 0x1f)

struct mc_key {
	uint16_t code;
	uint8_t mods;
};

#endif
