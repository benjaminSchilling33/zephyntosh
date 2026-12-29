/*
 * mactext renderer: every span drawn by mtr_span() must equal a pixel by
 * pixel rendering of the same cells and leave all other pixels alone.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/ztest.h>

#include "mactext_render.h"

extern const uint8_t mactext_font_6x10[96][10];

#define LINES MT_CELL_H

static uint8_t fb[LINES * MTR_STRIDE] __aligned(4);
static uint8_t before[LINES * MTR_STRIDE];
static char chars[MT_COLS];
static uint8_t attrs[MT_COLS];

/* pixel x of scan line y, in the renderer's word layout */
static int px(const uint8_t *buf, int x, int y)
{
	const uint16_t *w = (const uint16_t *)(buf + y * MTR_STRIDE);

	return (w[x >> 4] >> (15 - (x & 15))) & 1;
}

static int ref_px(int col, int x, int y, int invcol)
{
	unsigned char c = (unsigned char)chars[col];
	int g = (c >= 0x20 && c <= 0x7F) ? c - 0x20 : '?' - 0x20;
	int p = x - MT_ORIGIN_X - MT_CELL_W * col;
	int bit = (mactext_font_6x10[g][y] >> (7 - p)) & 1;
	int inv = (attrs[col] & 1) ^ (col == invcol);

	return bit ^ inv;
}

/* deterministic xorshift32, so that a failure can be reproduced */
static uint32_t rng_state = 0x2545F491U;

static uint32_t rand32(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static uint32_t rnd(uint32_t n)
{
	return rand32() % n;
}

static void check_span(int c0, int c1, int invcol)
{
	for (size_t i = 0; i < sizeof(fb); i++) {
		fb[i] = (uint8_t)rand32();
	}
	memcpy(before, fb, sizeof(fb));
	mtr_span(fb, chars, attrs, c0, c1, invcol);
	for (int y = 0; y < LINES; y++) {
		for (int x = 0; x < MTR_STRIDE * 8; x++) {
			int col = (x - MT_ORIGIN_X) / MT_CELL_W;
			bool in = x >= MT_ORIGIN_X && col >= c0 && col < c1;
			int want = in ? ref_px(col, x, y, invcol) : px(before, x, y);

			zassert_equal(px(fb, x, y), want,
				      "span [%d,%d) inv %d: pixel %d,%d (cell %d) wrong", c0, c1,
				      invcol, x, y, col);
		}
	}
}

static void random_text(void)
{
	for (int c = 0; c < MT_COLS; c++) {
		chars[c] = (char)rnd(256); /* includes codes without a glyph */
		attrs[c] = rnd(4) == 0 ? 1 : 0;
	}
}

static void *setup(void)
{
	mtr_init(mactext_font_6x10);
	return NULL;
}

ZTEST(mactext_render, test_every_single_cell)
{
	random_text();
	for (int c = 0; c < MT_COLS; c++) {
		check_span(c, c + 1, -1);
		check_span(c, c + 1, c);
	}
}

ZTEST(mactext_render, test_full_rows)
{
	for (int i = 0; i < 8; i++) {
		random_text();
		check_span(0, MT_COLS, (int)rnd(MT_COLS + 10) - 5);
	}
}

ZTEST(mactext_render, test_random_spans)
{
	for (int i = 0; i < 300; i++) {
		int c0 = (int)rnd(MT_COLS);
		int c1 = c0 + 1 + (int)rnd(MT_COLS - c0);

		random_text();
		check_span(c0, c1, rnd(2) ? (int)rnd(MT_COLS) : -1);
	}
}

ZTEST(mactext_render, test_all_glyphs_all_phases)
{
	/* every glyph, normal and inverse, at each of the 8 cell positions */
	for (int g = 0; g < 96; g++) {
		for (int c = 0; c < MT_COLS; c++) {
			chars[c] = (char)(0x20 + (g + c) % 96);
			attrs[c] = (uint8_t)((g + c / 8) & 1);
		}
		check_span(0, MT_COLS, -1);
	}
}

ZTEST(mactext_render, test_move_fill)
{
	static uint8_t buf[720], ref[720]; /* s + n < 700 */

	for (int i = 0; i < 500; i++) {
		size_t d = rnd(200), s = d + rnd(200), n = rnd(300);
		uint8_t v = (uint8_t)rnd(256);

		for (size_t k = 0; k < sizeof(buf); k++) {
			buf[k] = ref[k] = (uint8_t)rand32();
		}
		mtr_move(buf + d, buf + s, n);
		memmove(ref + d, ref + s, n);
		zassert_mem_equal(buf, ref, sizeof(buf), "move %zu <- %zu (%zu)", d, s, n);
		mtr_fill(buf + s, v, n);
		memset(ref + s, v, n);
		zassert_mem_equal(buf, ref, sizeof(buf), "fill %zu (%zu)", s, n);
	}
}

ZTEST(mactext_render, test_copy_clear)
{
	static uint32_t a[400], b[400];

	for (int k = 0; k < 400; k++) {
		a[k] = b[k] = rand32();
	}
	mtr_copy_up(&a[10], &a[50], 800);
	memmove(&b[10], &b[50], 800);
	zassert_mem_equal(a, b, sizeof(a));
	mtr_copy_down(&a[60], &a[20], 1200);
	memmove(&b[60], &b[20], 1200);
	zassert_mem_equal(a, b, sizeof(a));
	mtr_clear(&a[3], 400);
	memset(&b[3], 0, 400);
	zassert_mem_equal(a, b, sizeof(a));
}

ZTEST_SUITE(mactext_render, NULL, setup, NULL, NULL, NULL);
