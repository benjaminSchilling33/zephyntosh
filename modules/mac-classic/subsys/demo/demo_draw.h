/*
 * zdemo drawing primitives on 1-bit bitmaps laid out like the compact Mac
 * frame buffer (512x342, 16 longs per row, MSB = leftmost pixel, 1 = black)
 * and the effect renderers (demo_fx.c). Mac only (big-endian longs).
 *
 * The 68000 has 16 x 16 bit multiplies only (32-bit products and all
 * divisions are library calls of hundreds of cycles) and shifts cost 2
 * cycles per bit: hot paths use int16 products, tables and masks from
 * tables.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZDEMO_DRAW_H_
#define ZDEMO_DRAW_H_

#include <stdbool.h>
#include <stdint.h>
#include <mac/demo.h>

#define DD_LPR   (DEMO_STRIDE / 4) /* longs per row */
#define DD_LONGS (DD_LPR * DEMO_H)
#define DD_BLACK 0xFFFFFFFFu

/* 16 x 16 -> 32 bit signed product (one muls.w) */
#define MUL16(a, b) ((int32_t)(int16_t)(a) * (int16_t)(b))

/* The frame buffer and an off-screen buffer of the same layout. */
uint32_t *dd_screen(void);
extern uint32_t dd_back[DD_LONGS];

/* dither longs: dd_pat[level][row & 3] (screen bits, level = brightness) */
extern uint32_t dd_pat[DEMO_LEVELS][4];
/* dd_lmask[n]: pixels n..31 of a long; dd_rmask[n]: pixels 0..n */
extern const uint32_t dd_lmask[32], dd_rmask[32];
/* full-wave sine, Q14, 1024 steps */
extern int16_t dd_sin[DEMO_ANG];

static inline int fsin(int a, int amp)
{
	return (int)(MUL16(amp, dd_sin[a & DEMO_ANG_MSK]) >> DEMO_Q);
}

static inline int fcos(int a, int amp)
{
	return fsin(a + DEMO_ANG / 4, amp);
}

void dd_init(void); /* tables (once) */

static inline uint32_t *dd_row(uint32_t *buf, int y)
{
	return buf + (y << 4);
}

/* rows [y0, y1) */
void dd_fill(uint32_t *buf, int y0, int y1, uint32_t v);
void dd_copy(uint32_t *dst, const uint32_t *src, int y0, int y1);
/* darken: OR the black pixels of brightness `level` (16: no change) */
void dd_fade(uint32_t *buf, int y0, int y1, int level);

/* pixels [x0, x1) of row y := pat (clipped) */
void dd_span(uint32_t *buf, int y, int x0, int x1, uint32_t pat);
/* rectangle in brightness `level` (clipped) */
void dd_rect(uint32_t *buf, int x, int y, int w, int h, int level);
/* convex polygon (n <= 8 points, any winding), brightness level */
void dd_poly(uint32_t *buf, const int16_t *xy, int n, int level);
/* 1-pixel line, white (true) or black */
void dd_line(uint32_t *buf, int x0, int y0, int x1, int y1, bool white);

static inline void dd_pixel(uint32_t *buf, int x, int y, bool white)
{
	if ((unsigned int)x < DEMO_W && (unsigned int)y < DEMO_H) {
		uint32_t *p = buf + (y << 4) + (x >> 5);
		uint32_t m = 0x80000000u >> (x & 31);

		*p = white ? (*p & ~m) : (*p | m);
	}
}

/*
 * Text in the 6x10 console font scaled sx x sy, top-left at (x, y),
 * white (clear bits) or black. Returns the width drawn. `n` characters
 * (-1: whole string).
 */
int dd_text(uint32_t *buf, int x, int y, const char *s, int n, int sx, int sy, bool white);
int dd_text_width(const char *s, int sx);
/* one font row of glyph g (bit 7 = left), r = 0..9 */
uint8_t dd_glyph_row(int g, int r);

/* ---- dirty rectangles: what changed in dd_back since the last copy ---- */
#define DD_DIRTY_MAX 400
struct dd_box {
	int16_t l0, l1; /* longs [l0, l1) */
	int16_t y0, y1; /* rows [y0, y1) */
};
struct dd_dirty {
	int n;
	struct dd_box b[DD_DIRTY_MAX];
};

/* add pixels [x0, x1) x [y0, y1) (clipped, widened to whole longs) */
void dd_dirty_add(struct dd_dirty *d, int x0, int y0, int x1, int y1);
void dd_dirty_fill(uint32_t *buf, const struct dd_dirty *d, uint32_t v);
void dd_dirty_copy(uint32_t *dst, const uint32_t *src, const struct dd_dirty *d);
void dd_box_copy(uint32_t *dst, const uint32_t *src, const struct dd_box *b);

/* ---- effects (demo_fx.c) ---- */
/* Precalculation in slices: returns the progress 0..256 (256: done). */
int fx_precalc_step(void);
/* enter part p (draws its static parts) / one frame at local time t */
void fx_enter(int part);
void fx_frame(int part, uint32_t t, uint32_t len);

#endif /* ZDEMO_DRAW_H_ */
