/*
 * mactext glyph renderer (internal to drivers/console/mactext.c; portable so
 * that it can be unit-tested on native_sim).
 *
 * Frame buffer layout: MTR_STRIDE bytes per scan line, read as big-endian
 * 16-bit words: bit 15 of word w is pixel 16 * w (on the 68000 this is
 * bit 7 of the even byte, i.e. the Mac screen layout). The text grid has
 * MT_COLS x 6-pixel cells starting at pixel MT_ORIGIN_X.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_MACTEXT_RENDER_H_
#define MAC_MACTEXT_RENDER_H_

#include <stddef.h>
#include <stdint.h>

#include <mac/mactext.h>

#define MTR_STRIDE 64 /* bytes per scan line */

/* Build the pre-shifted glyph tables (~42 KB) from the 6x10 font. */
void mtr_init(const uint8_t font[96][10]);

/*
 * Draw cells [c0, c1) of one text row (0 <= c0 < c1 <= MT_COLS) from the
 * shadow chars/attrs of that row. `top` is the first scan line of the row.
 * Cell `invcol` (or none if < 0) is drawn inverted (the cursor). Pixels
 * outside the cells are not touched.
 */
void mtr_span(uint8_t *top, const char *chars, const uint8_t *attrs, int c0, int c1, int invcol);

/* Copy n bytes forward / backward (n a multiple of 40, long aligned). */
void mtr_copy_up(void *dst, const void *src, size_t n);
void mtr_copy_down(void *dst, const void *src, size_t n);
/* Shadow buffer helpers: forward move (dst <= src, may overlap), fill. */
void mtr_move(void *dst, const void *src, size_t n);
void mtr_fill(void *dst, uint8_t v, size_t n);
/* Fill n bytes (multiple of 40, long aligned) with zero (white). */
void mtr_clear(void *dst, size_t n);

#endif /* MAC_MACTEXT_RENDER_H_ */
