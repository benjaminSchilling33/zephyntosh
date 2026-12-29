/*
 * zdemo drawing primitives: fills, copies, fades, dithered spans and
 * convex polygons, lines, scaled text and dirty rectangles on 1-bit
 * bitmaps with the layout of the compact Mac frame buffer (16 longs per
 * row, MSB = left, 1 = black). The 68000 is big-endian, so a long holds 32
 * pixels in screen order; all inner loops work on aligned longs.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

#include "demo_draw.h"

#define FB_NODE   DT_CHOSEN(mac_text_console)
#define FB_BASE   DT_REG_ADDR(FB_NODE)
#define FB_W      DT_PROP(FB_NODE, width)
#define FB_H      DT_PROP(FB_NODE, height)
#define FB_STRIDE DT_PROP(FB_NODE, stride)

BUILD_ASSERT(FB_W == DEMO_W && FB_H == DEMO_H && FB_STRIDE == DEMO_STRIDE,
	     "zdemo expects the 512x342 screen");
BUILD_ASSERT((FB_BASE & 3) == 0, "frame buffer is long aligned");

extern const uint8_t mactext_font_6x10[96][10];

uint32_t dd_back[DD_LONGS] __aligned(4);
uint32_t dd_pat[DEMO_LEVELS][4];
int16_t dd_sin[DEMO_ANG];

#define LM(n) (0xFFFFFFFFu >> (n))
#define RM(n) (0xFFFFFFFFu << (31 - (n)))
const uint32_t dd_lmask[32] = {
	LM(0), LM(1), LM(2), LM(3), LM(4), LM(5), LM(6), LM(7), LM(8), LM(9), LM(10),
	LM(11), LM(12), LM(13), LM(14), LM(15), LM(16), LM(17), LM(18), LM(19), LM(20),
	LM(21), LM(22), LM(23), LM(24), LM(25), LM(26), LM(27), LM(28), LM(29), LM(30), LM(31),
};
const uint32_t dd_rmask[32] = {
	RM(0), RM(1), RM(2), RM(3), RM(4), RM(5), RM(6), RM(7), RM(8), RM(9), RM(10),
	RM(11), RM(12), RM(13), RM(14), RM(15), RM(16), RM(17), RM(18), RM(19), RM(20),
	RM(21), RM(22), RM(23), RM(24), RM(25), RM(26), RM(27), RM(28), RM(29), RM(30), RM(31),
};

uint32_t *dd_screen(void)
{
	return (uint32_t *)FB_BASE;
}

void dd_init(void)
{
	for (int l = 0; l < DEMO_LEVELS; l++) {
		for (int r = 0; r < 4; r++) {
			dd_pat[l][r] = demo_dither_long(l, r);
		}
	}
	for (int a = 0; a < DEMO_ANG; a++) {
		dd_sin[a] = demo_sin(a);
	}
}

/* 16 longs: one row, unrolled */
#define ROW16(stmt)                                                                         \
	do {                                                                                \
		stmt; stmt; stmt; stmt; stmt; stmt; stmt; stmt;                             \
		stmt; stmt; stmt; stmt; stmt; stmt; stmt; stmt;                             \
	} while (0)

void dd_fill(uint32_t *buf, int y0, int y1, uint32_t v)
{
	uint32_t *p = dd_row(buf, y0);

	for (int y = y0; y < y1; y++) {
		ROW16(*p++ = v);
	}
}

void dd_copy(uint32_t *dst, const uint32_t *src, int y0, int y1)
{
	uint32_t *d = dd_row(dst, y0);
	const uint32_t *s = src + (y0 << 4);

	for (int y = y0; y < y1; y++) {
		ROW16(*d++ = *s++);
	}
}

void dd_fade(uint32_t *buf, int y0, int y1, int level)
{
	uint32_t *p = dd_row(buf, y0);
	const uint32_t *pat;

	if (level >= 16) {
		return;
	}
	pat = dd_pat[MAX(level, 0)];
	for (int y = y0; y < y1; y++) {
		uint32_t v = pat[y & 3];

		ROW16(*p++ |= v);
	}
}

void dd_span(uint32_t *buf, int y, int x0, int x1, uint32_t pat)
{
	uint32_t *p, *e;
	uint32_t m0, m1;

	if ((unsigned int)y >= DEMO_H) {
		return;
	}
	x0 = MAX(x0, 0);
	x1 = MIN(x1, DEMO_W);
	if (x0 >= x1) {
		return;
	}
	x1--;
	p = dd_row(buf, y) + (x0 >> 5);
	e = dd_row(buf, y) + (x1 >> 5);
	m0 = dd_lmask[x0 & 31];
	m1 = dd_rmask[x1 & 31];
	if (p == e) {
		m0 &= m1;
		*p = (*p & ~m0) | (pat & m0);
		return;
	}
	*p = (*p & ~m0) | (pat & m0);
	p++;
	while (p < e) {
		*p++ = pat;
	}
	*p = (*p & ~m1) | (pat & m1);
}

void dd_rect(uint32_t *buf, int x, int y, int w, int h, int level)
{
	const uint32_t *pat = dd_pat[CLAMP(level, 0, 16)];
	int x1 = MIN(x + w, DEMO_W) - 1, y1 = MIN(y + h, DEMO_H);
	int l0, l1;
	uint32_t m0, m1;
	uint32_t *row;

	x = MAX(x, 0);
	y = MAX(y, 0);
	if (x > x1 || y >= y1) {
		return;
	}
	l0 = x >> 5;
	l1 = x1 >> 5;
	m0 = dd_lmask[x & 31];
	m1 = dd_rmask[x1 & 31];
	row = dd_row(buf, y);
	if (l0 == l1) {
		uint32_t m = m0 & m1, *p = row + l0;

		for (int yy = y; yy < y1; yy++, p += DD_LPR) {
			*p = (*p & ~m) | (pat[yy & 3] & m);
		}
		return;
	}
	for (int yy = y; yy < y1; yy++, row += DD_LPR) {
		uint32_t v = pat[yy & 3], *p = row + l0;

		*p = (*p & ~m0) | (v & m0);
		for (p++; p < row + l1; p++) {
			*p = v;
		}
		*p = (*p & ~m1) | (v & m1);
	}
}

static int16_t poly_l[DEMO_H], poly_r[DEMO_H];

void dd_poly(uint32_t *buf, const int16_t *xy, int n, int level)
{
	const uint32_t *pat = dd_pat[CLAMP(level, 0, 16)];
	int ymin = 32767, ymax = -32768;

	for (int i = 0; i < n; i++) {
		ymin = MIN(ymin, xy[2 * i + 1]);
		ymax = MAX(ymax, xy[2 * i + 1]);
	}
	ymin = MAX(ymin, 0);
	ymax = MIN(ymax, DEMO_H - 1);
	if (ymin > ymax) {
		return;
	}
	for (int y = ymin; y <= ymax; y++) {
		poly_l[y] = 32767;
		poly_r[y] = -32768;
	}
	for (int i = 0; i < n; i++) {
		int j = (i + 1 == n) ? 0 : i + 1;
		int xa = xy[2 * i], ya = xy[2 * i + 1], xb = xy[2 * j], yb = xy[2 * j + 1];
		int32_t x, dx;
		int y0, y1;

		if (ya > yb) {
			int t;

			t = xa; xa = xb; xb = t;
			t = ya; ya = yb; yb = t;
		}
		if (ya == yb) {
			if ((unsigned int)ya < DEMO_H) {
				poly_l[ya] = (int16_t)MIN(poly_l[ya], MIN(xa, xb));
				poly_r[ya] = (int16_t)MAX(poly_r[ya], MAX(xa, xb));
			}
			continue;
		}
		/* one division per edge */
		dx = ((int32_t)(xb - xa) << 16) / (yb - ya);
		x = ((int32_t)xa << 16) + 0x8000;
		y0 = ya;
		y1 = MIN(yb, ymax);
		if (y0 < ymin) {
			x += dx * (ymin - y0);
			y0 = ymin;
		}
		for (int y = y0; y <= y1; y++, x += dx) {
			int16_t xi = (int16_t)(x >> 16);

			if (xi < poly_l[y]) {
				poly_l[y] = xi;
			}
			if (xi > poly_r[y]) {
				poly_r[y] = xi;
			}
		}
	}
	for (int y = ymin; y <= ymax; y++) {
		if (poly_l[y] <= poly_r[y]) {
			dd_span(buf, y, poly_l[y], poly_r[y] + 1, pat[y & 3]);
		}
	}
}

void dd_line(uint32_t *buf, int x0, int y0, int x1, int y1, bool white)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
	int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? DD_LPR : -DD_LPR;
	int err = dx + dy;
	uint32_t *p, m;

	if (dx > 2048 || -dy > 2048) {
		return; /* garbage coordinates */
	}
	if ((unsigned int)x0 >= DEMO_W || (unsigned int)x1 >= DEMO_W ||
	    (unsigned int)y0 >= DEMO_H || (unsigned int)y1 >= DEMO_H) {
		/* partly off the screen: pixel by pixel with clipping */
		sy = sy > 0 ? 1 : -1;
		for (;;) {
			dd_pixel(buf, x0, y0, white);
			if (x0 == x1 && y0 == y1) {
				break;
			}
			int e2 = 2 * err;

			if (e2 >= dy) {
				err += dy;
				x0 += sx;
			}
			if (e2 <= dx) {
				err += dx;
				y0 += sy > 0 ? 1 : -1;
			}
		}
		return;
	}
	/* on the screen: walk a pointer and a one-bit mask */
	p = dd_row(buf, y0) + (x0 >> 5);
	m = 0x80000000u >> (x0 & 31);
	for (int n = MAX(dx, -dy); n >= 0; n--) {
		*p = white ? (*p & ~m) : (*p | m);
		int e2 = 2 * err;

		if (e2 >= dy) {
			err += dy;
			if (sx > 0) {
				m >>= 1;
				if (m == 0) {
					m = 0x80000000u;
					p++;
				}
			} else {
				m <<= 1;
				if (m == 0) {
					m = 1;
					p--;
				}
			}
		}
		if (e2 <= dx) {
			err += dx;
			p += sy;
		}
	}
}

uint8_t dd_glyph_row(int g, int r)
{
	return mactext_font_6x10[g % 96][r];
}

int dd_text_width(const char *s, int sx)
{
	return (int)MUL16(strlen(s), 6 * sx);
}

/* OR (black) or clear (white) the left-aligned 32-bit mask m at pixel x of row p */
static inline void put_mask(uint32_t *p, int x, uint32_t m, bool white)
{
	int l = x >> 5;
	unsigned int sh = (unsigned int)x & 31u;
	uint32_t a = m >> sh, b = sh ? m << (32u - sh) : 0;

	if (l >= 0 && l < DD_LPR) {
		p[l] = white ? (p[l] & ~a) : (p[l] | a);
	}
	if (b != 0 && l + 1 >= 0 && l + 1 < DD_LPR) {
		p[l + 1] = white ? (p[l + 1] & ~b) : (p[l + 1] | b);
	}
}

int dd_text(uint32_t *buf, int x, int y, const char *s, int n, int sx, int sy, bool white)
{
	uint32_t cm[6];
	int x0 = x, adv;

	sx = CLAMP(sx, 1, 5);
	adv = 6 * sx;
	/* pixel c of a glyph row -> sx bits of a left-aligned mask */
	for (int c = 0, sh = 0; c < 6; c++, sh += sx) {
		cm[c] = (0xFFFFFFFFu << (32 - sx)) >> sh;
	}
	for (int i = 0; s[i] != '\0' && (n < 0 || i < n); i++, x += adv) {
		const uint8_t *glyph = mactext_font_6x10[demo_glyph(s[i])];
		int yy = y;

		if (x <= -adv || x >= DEMO_W) {
			continue;
		}
		for (int r = 0; r < 10; r++, yy += sy) {
			uint8_t bits = glyph[r];
			uint32_t m = 0;

			if (bits == 0) {
				continue;
			}
			for (int c = 0; c < 6; c++) {
				if (bits & (0x80u >> c)) {
					m |= cm[c];
				}
			}
			for (int k = 0; k < sy; k++) {
				if ((unsigned int)(yy + k) < DEMO_H) {
					put_mask(dd_row(buf, yy + k), x, m, white);
				}
			}
		}
	}
	return x - x0;
}

/* ------------------------------------------------- dirty rectangles --- */

void dd_dirty_add(struct dd_dirty *d, int x0, int y0, int x1, int y1)
{
	struct dd_box *b;

	x0 = MAX(x0, 0);
	y0 = MAX(y0, 0);
	x1 = MIN(x1, DEMO_W);
	y1 = MIN(y1, DEMO_H);
	if (x0 >= x1 || y0 >= y1) {
		return;
	}
	if (d->n >= DD_DIRTY_MAX) {
		/* full: grow the last box to cover this one too */
		b = &d->b[DD_DIRTY_MAX - 1];
		b->l0 = (int16_t)MIN(b->l0, x0 >> 5);
		b->l1 = (int16_t)MAX(b->l1, (x1 + 31) >> 5);
		b->y0 = (int16_t)MIN(b->y0, y0);
		b->y1 = (int16_t)MAX(b->y1, y1);
		return;
	}
	b = &d->b[d->n++];
	b->l0 = (int16_t)(x0 >> 5);
	b->l1 = (int16_t)((x1 + 31) >> 5);
	b->y0 = (int16_t)y0;
	b->y1 = (int16_t)y1;
}

void dd_dirty_fill(uint32_t *buf, const struct dd_dirty *d, uint32_t v)
{
	for (int i = 0; i < d->n; i++) {
		const struct dd_box *b = &d->b[i];
		uint32_t *row = dd_row(buf, b->y0) + b->l0;
		int w = b->l1 - b->l0;

		for (int y = b->y0; y < b->y1; y++, row += DD_LPR) {
			uint32_t *p = row;

			for (int k = w; k > 0; k--) {
				*p++ = v;
			}
		}
	}
}

void dd_dirty_copy(uint32_t *dst, const uint32_t *src, const struct dd_dirty *d)
{
	for (int i = 0; i < d->n; i++) {
		dd_box_copy(dst, src, &d->b[i]);
	}
}

void dd_box_copy(uint32_t *dst, const uint32_t *src, const struct dd_box *b)
{
	{
		int off = (b->y0 << 4) + b->l0;
		uint32_t *drow = dst + off;
		const uint32_t *srow = src + off;
		int w = b->l1 - b->l0;

		for (int y = b->y0; y < b->y1; y++, drow += DD_LPR, srow += DD_LPR) {
			uint32_t *p = drow;
			const uint32_t *s = srow;

			for (int k = w; k > 0; k--) {
				*p++ = *s++;
			}
		}
	}
}
