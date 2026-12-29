/*
 * Zephyr shell on the compact Mac's screen and ADB keyboard
 * (subsys/shell/shell_mac.c).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_SHELL_MAC_H_
#define MAC_SHELL_MAC_H_

#include <stdbool.h>
#include <zephyr/shell/shell.h>

/* The shell instance drawn on the built-in screen. */
const struct shell *shell_backend_mac_get_ptr(void);

/*
 * Hand the screen and the keyboard to another program (e.g. maccon) and
 * back. While suspended the shell's output is dropped and keys are not
 * delivered to it; shell_mac_suspend(false) clears the screen.
 */
void shell_mac_suspend(bool suspend);
bool shell_mac_suspended(void);

#endif /* MAC_SHELL_MAC_H_ */
