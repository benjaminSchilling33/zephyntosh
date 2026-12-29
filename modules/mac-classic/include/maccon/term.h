/*
 * maccon terminal abstraction (output side).
 *
 * A backend is a `struct term` with a table of operations. Two kinds exist:
 *
 *  - GRID backends (TERM_CAP_GRID): a fixed cols x rows character cell
 *    screen with absolute addressing. The UI draws a status bar (row 0),
 *    an output/scrollback region, a separator and an input area. Examples:
 *    the Mac framebuffer text console (term_mactext.c) and the ANSI/VT100
 *    emulation of the same layout for native_sim (term_uart.c, "ansi").
 *
 *  - STREAM backends (no TERM_CAP_GRID): a dumb, sequential teletype
 *    (UART/printk). Only write() and bell() are used; the UI prints the
 *    server text verbatim and edits the input line with BS/space.
 *
 * Coordinates are 0-based, row 0 is the top. All text is 7-bit ASCII
 * (0x20..0x7E); the UI never passes control characters to put().
 * Every operation must be cheap to call repeatedly; flush() marks the end
 * of an update batch (a backend may defer work until then).
 */
#ifndef MACCON_TERM_H_
#define MACCON_TERM_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TERM_CAP_GRID    0x01u /* absolute addressing, put/clear/scroll */
#define TERM_CAP_RULE    0x02u /* rule() draws a horizontal line */

#define TERM_ATTR_NORMAL  0x00u
#define TERM_ATTR_INVERSE 0x01u /* white on black on the Mac */

struct term;

struct term_ops {
	/* GRID: draw n chars of s at (row, col); never wraps (clip at cols). */
	void (*put)(struct term *t, int row, int col, const char *s, int n, uint8_t attr);
	/* GRID: blank from (row, col) to the end of the row with attr. */
	void (*clear_eol)(struct term *t, int row, int col, uint8_t attr);
	/* GRID: scroll rows top..bottom (inclusive) by n lines. n > 0 moves the
	 * content up (new blank lines appear at the bottom), n < 0 down.
	 * |n| is always < bottom - top + 1. */
	void (*scroll)(struct term *t, int top, int bottom, int n);
	/* GRID: show the text cursor at (row, col), or hide it. */
	void (*cursor)(struct term *t, int row, int col, bool visible);
	/* GRID, optional (TERM_CAP_RULE): draw a separator line in row. */
	void (*rule)(struct term *t, int row);
	/* STREAM: write raw bytes (may contain \r \n \b). GRID: unused. */
	void (*write)(struct term *t, const char *s, size_t n);
	/* Audible/visual bell. Optional. */
	void (*bell)(struct term *t);
	/* End of an update batch. Optional. */
	void (*flush)(struct term *t);
};

struct term {
	const struct term_ops *ops;
	uint16_t cols;
	uint16_t rows;
	uint8_t caps;
	void *ctx; /* backend private */
};

#ifdef __cplusplus
}
#endif
#endif /* MACCON_TERM_H_ */
