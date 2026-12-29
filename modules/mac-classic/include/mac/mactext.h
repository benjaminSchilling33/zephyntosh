/*
 * mactext: text console on the compact Macintosh 512x342 1-bit screen.
 *
 * 6x10 font -> MT_COLS x MT_ROWS cells (85 x 34). The driver keeps a shadow
 * copy of characters and attributes (mt_get_cell), so applications can
 * redraw, and tests can read the screen contents from memory.
 *
 * printk()/stdout go through mt_putc() while the console is attached
 * (default). An application that wants to own the screen (e.g. a terminal
 * client with a status line) calls mt_console_attach(false); printk output
 * then only goes to the previous hook (SCC UART).
 *
 * All functions may be called from any context (they take a spinlock).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_MACTEXT_H_
#define MAC_MACTEXT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MT_COLS 85
#define MT_ROWS 34
#define MT_CELL_W 6
#define MT_CELL_H 10
/* Pixel position of cell (row, col): (MT_ORIGIN_X + col * MT_CELL_W, MT_ORIGIN_Y + row * MT_CELL_H) */
#define MT_ORIGIN_X 1
#define MT_ORIGIN_Y 1

/* Attributes */
#define MT_ATTR_NORMAL  0x00
#define MT_ATTR_INVERSE 0x01

/*
 * Stream output: \r \n \b \t \f, wrap, scroll region, and an ANSI subset:
 * ESC[r;cH, ESC[nA/B/C/D, ESC[nJ, ESC[nK, ESC[0/7/27m (inverse video).
 */
void mt_putc(char c);
void mt_write(const char *s, size_t len);
void mt_puts(const char *s);
/*
 * Stream output is drawn in batches (and scrolled in jumps while it keeps
 * coming): at the end of mt_write(), at a newline of mt_putc(), otherwise
 * within CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS. mt_flush() draws it now.
 * All other functions below start by doing the same.
 */
void mt_flush(void);

/* Cell level */
void mt_put_cell(int row, int col, char c, uint8_t attr);
void mt_put_str(int row, int col, const char *s, uint8_t attr); /* no wrap, clipped */
void mt_put_run(int row, int col, const char *s, int n, uint8_t attr); /* n chars, clipped */
char mt_get_cell(int row, int col, uint8_t *attr);
void mt_clear(void);                       /* whole screen, cursor home */
void mt_clear_rows(int top, int bottom);   /* inclusive */
void mt_clear_eol(int row, int col);
void mt_set_row_attr(int row, uint8_t attr); /* e.g. inverse status line */

/* Scrolling: rows top..bottom (inclusive) move up by n (n < 0: down) */
void mt_scroll(int top, int bottom, int n);
/* Scroll region used by mt_putc (default: whole screen) */
void mt_set_region(int top, int bottom);

/* Cursor */
void mt_goto(int row, int col);
void mt_get_cursor(int *row, int *col);
void mt_cursor_show(bool show);           /* inverse block at the cursor */
void mt_set_attr(uint8_t attr);           /* attribute used by mt_putc */

/* Misc */
void mt_bell(void);                        /* visual bell: flash the screen */
void mt_console_attach(bool attach);      /* printk/stdout -> screen on/off */
void mt_draw_hline(int y, int x0, int x1); /* pixel rule (e.g. separator) */
/*
 * Copy a packed 1 bpp bitmap (MSB = leftmost pixel, 1 = black, w/8 bytes
 * per row) to the frame buffer at pixel (x, y). x and w must be multiples
 * of 8; rows above the screen (y < 0) or below it are clipped. The text
 * shadow buffer is not changed: text drawn into those cells later, or
 * mt_clear(), overwrites the bitmap; scrolling moves it with the text.
 * Returns 0 or -EINVAL.
 */
int mt_draw_bitmap(int x, int y, int w, int h, const uint8_t *bits);

#endif /* MAC_MACTEXT_H_ */
