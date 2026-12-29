/*
 * zblocks drawing on the compact Mac frame buffer (512x342, 1 bit, 64 bytes
 * per row, MSB = leftmost pixel, 1 = black).
 *
 * A well cell is 16x16 pixels at an even byte offset, so drawing one is 16
 * aligned 16-bit stores. Every piece kind has its own 1-bit pattern inside a
 * black outline; the 1-pixel gap on the right and bottom of each cell keeps
 * neighbouring cells apart, and a dot in the corner of the gap gives the
 * empty well a faint grid.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>
#include <mac/mactext.h>

#include "blocks_draw.h"

#define FB_NODE   DT_CHOSEN(mac_text_console)
#define FB_BASE   DT_REG_ADDR(FB_NODE)
#define FB_W      DT_PROP(FB_NODE, width)
#define FB_H      DT_PROP(FB_NODE, height)
#define FB_STRIDE DT_PROP(FB_NODE, stride)

BUILD_ASSERT(FB_W == 512 && FB_H == 342, "zblocks expects the 512x342 screen");
BUILD_ASSERT((BD_WELL_X % 16) == 0, "cells must be 16-bit aligned");
BUILD_ASSERT((BD_BOX_X % 8) == 0, "preview boxes must be byte aligned");
BUILD_ASSERT(BD_WELL_Y1 + BD_FRAME <= FB_H, "the well fits on the screen");

uint16_t zblocks_pat[BD_PATS][BD_CELL];

static inline uint8_t *fb_row(int y)
{
	return (uint8_t *)(FB_BASE + (uintptr_t)y * FB_STRIDE);
}

/* Pattern inside the outline, x/y = 2..13 (cell pixels 0..15) */
static bool fill(int pat, int x, int y)
{
	switch (pat) {
	case BLK_I: /* solid, with a white ring inside the outline */
		return x >= 2 && x <= 12 && y >= 2 && y <= 12;
	case BLK_O: /* checkerboard */
		return ((x + y) & 1) == 0;
	case BLK_T: /* horizontal lines */
		return (y & 1) == 0;
	case BLK_S: /* diagonal stripes */
		return ((x + y) & 3) == 0;
	case BLK_Z: /* the other diagonal */
		return ((x - y) & 3) == 0;
	case BLK_J: /* vertical lines */
		return (x & 1) == 0;
	case BLK_L: /* hollow with a solid core */
		return x >= 5 && x <= 9 && y >= 5 && y <= 9;
	case BD_PAT_DEAD: /* sparse grey */
		return (x & 1) == 0 && (y & 1) == 0;
	default:
		return false;
	}
}

void bd_init(void)
{
	for (int p = 0; p < BD_PATS; p++) {
		for (int y = 0; y < BD_CELL; y++) {
			uint16_t v = 0;

			for (int x = 0; x < BD_CELL; x++) {
				bool on;
				bool edge = x == 0 || x == 14 || y == 0 || y == 14;
				bool in = x <= 14 && y <= 14;

				if (p == BD_PAT_EMPTY) {
					on = false;
				} else if (p == BD_PAT_FLASH) {
					on = true;
				} else if (p == BD_PAT_GHOST) {
					on = in && edge && ((x + y) & 1) == 0;
				} else if (p == BD_PAT_DEAD) {
					on = in && fill(p, x, y);
				} else {
					on = in && (edge || fill(p, x, y));
				}
				/* the grid dot in the corner of the gap */
				if (x == 15 && y == 15) {
					on = true;
				}
				if (on) {
					v |= (uint16_t)(0x8000u >> x);
				}
			}
			zblocks_pat[p][y] = v;
		}
	}
}

void bd_cell(int col, int row, uint8_t pat)
{
	const uint16_t *s = zblocks_pat[pat];
	uint16_t *p = (uint16_t *)(fb_row(BD_WELL_Y + row * BD_CELL) + BD_WELL_X / 8) + col;

	for (int i = 0; i < BD_CELL; i++) {
		*p = s[i];
		p += FB_STRIDE / 2;
	}
}

/* Set a w x h pixel rectangle black (slow, only for the static parts). */
static void rect(int x, int y, int w, int h)
{
	for (int yy = y; yy < y + h; yy++) {
		uint8_t *r = fb_row(yy);

		for (int xx = x; xx < x + w; xx++) {
			r[xx >> 3] |= (uint8_t)(0x80u >> (xx & 7));
		}
	}
}

static void frame_box(int x, int y, int w, int h)
{
	/* 2-pixel frame, 2 pixels outside the box */
	rect(x - 4, y - 4, w + 8, 2);
	rect(x - 4, y + h + 2, w + 8, 2);
	rect(x - 4, y - 4, 2, h + 8);
	rect(x + w + 2, y - 4, 2, h + 8);
}

/* 4x5 letters of the title, our own block font (bit 3 = left) */
static const uint8_t title_font[7][5] = {
	{0xF, 0x1, 0x6, 0x8, 0xF}, /* Z */
	{0xE, 0x9, 0xE, 0x9, 0xE}, /* B */
	{0x8, 0x8, 0x8, 0x8, 0xF}, /* L */
	{0x6, 0x9, 0x9, 0x9, 0x6}, /* O */
	{0x7, 0x8, 0x8, 0x8, 0x7}, /* C */
	{0x9, 0xA, 0xC, 0xA, 0x9}, /* K */
	{0x7, 0x8, 0x6, 0x1, 0xE}, /* S */
};

#define TITLE_X     12
#define TITLE_Y     13
#define TITLE_PITCH 4

static void title(void)
{
	for (int l = 0; l < 7; l++) {
		for (int r = 0; r < 5; r++) {
			for (int c = 0; c < 4; c++) {
				if (title_font[l][r] & (8u >> c)) {
					int x = TITLE_X + (l * 5 + c) * TITLE_PITCH;
					int y = TITLE_Y + r * TITLE_PITCH;

					/* each dot is a tiny block: 3x3 with a shadow pixel row */
					rect(x, y, TITLE_PITCH - 1, TITLE_PITCH - 1);
					rect(x + 1, y + TITLE_PITCH - 1, TITLE_PITCH - 1, 1);
				}
			}
		}
	}
}

void bd_screen(void)
{
	mt_cursor_show(false);
	mt_clear(); /* white screen, empty text shadow */
	/* the well: frame left, right and below */
	rect(BD_WELL_X - BD_FRAME, BD_WELL_Y, BD_FRAME, BLK_H * BD_CELL + BD_FRAME);
	rect(BD_WELL_X1, BD_WELL_Y, BD_FRAME, BLK_H * BD_CELL + BD_FRAME);
	rect(BD_WELL_X, BD_WELL_Y1, BLK_W * BD_CELL, BD_FRAME);
	for (int r = 0; r < BLK_H; r++) {
		for (int c = 0; c < BLK_W; c++) {
			bd_cell(c, r, BD_PAT_EMPTY);
		}
	}
	frame_box(BD_BOX_X, BD_NEXT_Y, BD_BOX_W, BD_BOX_H);
	frame_box(BD_BOX_X, BD_HOLD_Y, BD_BOX_W, BD_BOX_H);
	title();
}

void bd_preview(int y, uint8_t kind)
{
	uint16_t m;
	int top = 0, off = 0;

	for (int i = 0; i < BD_BOX_H; i++) {
		memset(fb_row(y + i) + BD_BOX_X / 8, 0, BD_BOX_W / 8);
	}
	if (kind == 0) {
		return;
	}
	m = blk_shapes[kind - 1][0];
	while (top < 2 && !(m & (0xF000u >> (4 * top)))) {
		top++;
	}
	/* three cells wide: centre it by half a cell (one byte) */
	if (kind != BLK_I && kind != BLK_O) {
		off = 1;
	}
	for (int r = 0; r < 2; r++) {
		for (int c = 0; c < 4; c++) {
			const uint16_t *s = zblocks_pat[kind];
			uint8_t *p;

			if (!(m & (0x8000u >> ((top + r) * 4 + c)))) {
				continue;
			}
			p = fb_row(y + r * BD_CELL) + BD_BOX_X / 8 + c * 2 + off;
			/* byte stores: the cell may sit at an odd address */
			for (int i = 0; i < BD_CELL; i++, p += FB_STRIDE) {
				p[0] = (uint8_t)(s[i] >> 8);
				p[1] = (uint8_t)s[i];
			}
		}
	}
}
