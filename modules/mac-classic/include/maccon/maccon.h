/* maccon runtime (Zephyr side) */
#ifndef MACCON_MACCON_H_
#define MACCON_MACCON_H_

#include <stdbool.h>
#include <stdint.h>
#include <maccon/keys.h>
#include <maccon/term.h>

#define MACCON_TERM_DEFAULT -1
#define MACCON_TERM_STREAM  0
#define MACCON_TERM_ANSI    1
#define MACCON_TERM_SCREEN  2

struct maccon_cfg {
	char server[64];
	uint16_t port;
	int8_t term;      /* MACCON_TERM_* */
	bool autoconnect;
};

/* Runtime configuration, initialised from Kconfig; may be overridden
 * before maccon_run() (native_sim: --maccon-server= etc.). */
extern struct maccon_cfg maccon_cfg;

/* Run the client forever (call from main()). */
int maccon_run(void);

/* true while maccon_run() owns the screen and the keyboard */
bool maccon_active(void);

/* Shell builds: optional delayed `opencode` (MACCON_SHELL_AUTOSTART_S). */
int maccon_shell_autostart(void);

/* Queue a key event; callable from ISRs and other threads. */
void maccon_key_push(struct mc_key k);

/* Backends */
struct term *maccon_term_uart(bool ansi);
struct term *maccon_term_mactext(void);
void maccon_input_uart_poll(int64_t now_ms);
int maccon_input_kbd_init(void);
/*
 * Deliver ADB keyboard keys (translated, with auto-repeat) to sink instead
 * of maccon, e.g. for another full-screen program; NULL restores maccon.
 * sink runs in the input thread or a timer ISR: it must not block.
 */
void maccon_kbd_redirect(void (*sink)(struct mc_key k));

#endif
