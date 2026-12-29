/*
 * maccon terminal backends on the console UART:
 *  - "stream": dumb teletype (write/bell only), for UART/printk consoles,
 *    QEMU and scripted tests;
 *  - "ansi": the Mac screen layout (status bar, scroll region, input line)
 *    emulated with VT100/ANSI escape sequences on a host terminal of at
 *    least CONFIG_MACCON_TERM_COLS x CONFIG_MACCON_TERM_ROWS.
 */
#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <maccon/maccon.h>

static const struct device *const uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static char obuf[512];
static size_t olen;

static void oflush(void)
{
	for (size_t i = 0; i < olen; i++) {
		uart_poll_out(uart, (unsigned char)obuf[i]);
	}
	olen = 0;
}

static void out(const char *s, size_t n)
{
	while (n--) {
		if (olen == sizeof(obuf)) {
			oflush();
		}
		obuf[olen++] = *s++;
	}
}

static void outs(const char *s)
{
	out(s, strlen(s));
}

static void outf_goto(int row, int col)
{
	char b[16];
	int n = snprintf(b, sizeof(b), "\033[%d;%dH", row + 1, col + 1);

	out(b, (size_t)n);
}

/* ------------------------------------------------------------ stream --- */

static void st_write(struct term *t, const char *s, size_t n)
{
	ARG_UNUSED(t);
	out(s, n);
}

static void any_bell(struct term *t)
{
	ARG_UNUSED(t);
	out("\a", 1);
}

static void any_flush(struct term *t)
{
	ARG_UNUSED(t);
	oflush();
}

static const struct term_ops stream_ops = {
	.write = st_write,
	.bell = any_bell,
	.flush = any_flush,
};

/* -------------------------------------------------------------- ansi --- */

static void an_put(struct term *t, int row, int col, const char *s, int n, uint8_t attr)
{
	if (col >= t->cols || n <= 0) {
		return;
	}
	if (n > t->cols - col) {
		n = t->cols - col;
	}
	outs("\033[?25l");
	outf_goto(row, col);
	if (attr & TERM_ATTR_INVERSE) {
		outs("\033[7m");
	}
	out(s, (size_t)n);
	if (attr & TERM_ATTR_INVERSE) {
		outs("\033[0m");
	}
}

static void an_clear_eol(struct term *t, int row, int col, uint8_t attr)
{
	char sp[16];
	int n = t->cols - col;

	/* Explicit blanks instead of ESC[K: the host terminal may be wider
	 * than our grid and must not be cleared beyond it. */
	memset(sp, ' ', sizeof(sp));
	outs("\033[?25l");
	outf_goto(row, col);
	if (attr & TERM_ATTR_INVERSE) {
		outs("\033[7m");
	}
	while (n > 0) {
		int m = n > 16 ? 16 : n;

		out(sp, (size_t)m);
		n -= m;
	}
	if (attr & TERM_ATTR_INVERSE) {
		outs("\033[0m");
	}
}

static void an_scroll(struct term *t, int top, int bottom, int n)
{
	char b[24];
	int l;

	ARG_UNUSED(t);
	l = snprintf(b, sizeof(b), "\033[%d;%dr", top + 1, bottom + 1);
	out(b, (size_t)l);
	l = snprintf(b, sizeof(b), "\033[%d%c", n > 0 ? n : -n, n > 0 ? 'S' : 'T');
	out(b, (size_t)l);
	outs("\033[r");
}

static void an_cursor(struct term *t, int row, int col, bool visible)
{
	ARG_UNUSED(t);
	outf_goto(row, col);
	outs(visible ? "\033[?25h" : "\033[?25l");
}

static const struct term_ops ansi_ops = {
	.put = an_put,
	.clear_eol = an_clear_eol,
	.scroll = an_scroll,
	.cursor = an_cursor,
	.bell = any_bell,
	.flush = any_flush,
};

static struct term uart_term;

struct term *maccon_term_uart(bool ansi)
{
	if (!device_is_ready(uart)) {
		return NULL;
	}
	uart_term.cols = CONFIG_MACCON_TERM_COLS;
	uart_term.rows = CONFIG_MACCON_TERM_ROWS;
	if (ansi) {
		uart_term.ops = &ansi_ops;
		uart_term.caps = TERM_CAP_GRID;
		outs("\033[0m\033[2J\033[H");
	} else {
		uart_term.ops = &stream_ops;
		uart_term.caps = 0;
	}
	oflush();
	return &uart_term;
}
