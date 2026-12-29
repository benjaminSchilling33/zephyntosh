/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ADB keyboard helpers: ADB keycode table, Mac/US keymap to ASCII.
 *
 * The ADB keyboard driver reports Zephyr INPUT_KEY_* codes. A console
 * consumer feeds every INPUT_EV_KEY event to mac_keymap_update() and then
 * calls mac_keymap_translate() for presses to get characters.
 *
 * Mac key -> INPUT_KEY mapping: Command = LEFTMETA (RIGHTMETA unused),
 * Option = LEFTALT / RIGHTALT, Control = LEFTCTRL / RIGHTCTRL, Shift =
 * LEFTSHIFT / RIGHTSHIFT (right-hand codes only with handler ID 3),
 * Delete = BACKSPACE, forward Delete (Extended keyboard) = DELETE,
 * Help = INSERT, keypad Clear = NUMLOCK, Power = POWER.
 */

#ifndef ZEPHYR_INCLUDE_INPUT_INPUT_ADB_H_
#define ZEPHYR_INCLUDE_INPUT_INPUT_ADB_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/** ADB keycodes used specially by the driver */
#define ADB_KEY_CAPSLOCK 0x39
#define ADB_KEY_POWER    0x7F

/** @brief Map an ADB keycode (0..0x7F) to INPUT_KEY_*; 0 if unmapped. */
uint16_t adb_keycode_to_input(uint8_t adb_keycode);

/** @name Modifier bits of struct mac_keymap_state */
/** @{ */
#define MAC_MOD_SHIFT   0x01
#define MAC_MOD_CONTROL 0x02
#define MAC_MOD_OPTION  0x04
#define MAC_MOD_COMMAND 0x08
#define MAC_MOD_CAPS    0x10 /**< Caps Lock is locked */
/** @} */

/** @brief Modifier state tracked by a keymap consumer. */
struct mac_keymap_state {
	uint8_t mods;
	uint8_t held; /**< internal: left/right modifier keys down */
};

/**
 * @brief Update the modifier state with one INPUT_EV_KEY event.
 *
 * Caps Lock: with CONFIG_INPUT_ADB_KBD_CAPSLOCK_PULSE each press toggles
 * the lock; without it, value 1 = locked, 0 = unlocked.
 *
 * @return true if @p code was a modifier (no character).
 */
bool mac_keymap_update(struct mac_keymap_state *st, uint16_t code, int32_t value);

/** @name mac_keymap_translate() result */
/** @{ */
#define MAC_KEYMAP_CHAR_MASK 0x0000FFFF  /**< ASCII (0..0x7F) or MAC_KEY_* */
#define MAC_KEYMAP_CMD       0x00010000  /**< Command was held */
#define MAC_KEYMAP_OPT       0x00020000  /**< Option was held */
#define MAC_KEYMAP_CANCEL    0x00040000  /**< Command-. or Control-C */

#define MAC_KEY_UP     0x0100
#define MAC_KEY_DOWN   0x0101
#define MAC_KEY_LEFT   0x0102
#define MAC_KEY_RIGHT  0x0103
#define MAC_KEY_HOME   0x0104
#define MAC_KEY_END    0x0105
#define MAC_KEY_PGUP   0x0106
#define MAC_KEY_PGDN   0x0107
#define MAC_KEY_HELP   0x0108
#define MAC_KEY_CLEAR  0x0109
#define MAC_KEY_POWER  0x010A
#define MAC_KEY_F(n)   (0x0110 + (n)) /**< F1..F15 */
/** @} */

/**
 * @brief Translate a key press to a character (US layout).
 *
 * Shift and Caps Lock (letters only) select upper case; Control gives
 * control characters (Control-C = 0x03); Command/Option set flags and
 * leave the unmodified character. Return and keypad Enter give '\\r',
 * Delete 0x08, forward Delete 0x7F, Esc 0x1B, Tab '\\t'.
 *
 * @return -1 if the key gives no character, else a combination of the
 *         character / MAC_KEY_* code and the MAC_KEYMAP_* flags.
 */
int32_t mac_keymap_translate(const struct mac_keymap_state *st, uint16_t code);

/** @brief True for the "cancel" chords: Command-. and Control-C. */
bool mac_keymap_is_cancel(const struct mac_keymap_state *st, uint16_t code);

/** @brief Caps Lock state as last reported by the ADB keyboard. */
bool input_adb_kbd_caps_locked(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_INPUT_INPUT_ADB_H_ */
