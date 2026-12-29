/*
 * native_sim only, compiled into the native simulator runner (host libc):
 * put the invoking terminal into raw mode while maccon runs, so that
 * Ctrl-C reaches maccon as 0x03 (cancel) instead of killing the process,
 * keys arrive one by one and are not echoed twice. Restored on exit.
 * Leave maccon with ":quit". Set MACCON_COOKED=1 to keep the tty as is.
 */
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#include "nsi_tasks.h"

static struct termios saved;
static int saved_ok;

static void maccon_tty_raw(void)
{
	struct termios t;

	if (getenv("MACCON_COOKED") != NULL || !isatty(STDIN_FILENO) ||
	    tcgetattr(STDIN_FILENO, &saved) != 0) {
		return;
	}
	saved_ok = 1;
	t = saved;
	t.c_iflag &= ~(ICRNL | INLCR | IGNCR | IXON | ISTRIP);
	t.c_lflag &= ~(ICANON | ISIG | IEXTEN | ECHO);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	(void)tcsetattr(STDIN_FILENO, TCSANOW, &t);
}

static void maccon_tty_restore(void)
{
	if (saved_ok) {
		(void)tcsetattr(STDIN_FILENO, TCSANOW, &saved);
	}
}

NSI_TASK(maccon_tty_raw, PRE_BOOT_2, 50);
NSI_TASK(maccon_tty_restore, ON_EXIT_POST, 50);
