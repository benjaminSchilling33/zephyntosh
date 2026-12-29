/*
 * zsnake drawing on the compact Mac frame buffer (512x342, 1 bit, 64 bytes
 * per row, MSB = leftmost pixel, 1 = black).
 *
 * Cells are byte aligned (8x8 pixels), so a cell is 8 byte writes. A step
 * draws the new head, turns the old head into body and clears the tail
 * cell: 24 bytes. Food and the bonus star are drawn only when they change.
 *
 * The sprite art below is ASCII and is also parsed by
 * tests/e2e/snow_snake.py for the frame-buffer check: keep the format.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>
#include <mac/mactext.h>

#include "snake_draw.h"

#define FB_NODE   DT_CHOSEN(mac_text_console)
#define FB_BASE   DT_REG_ADDR(FB_NODE)
#define FB_W      DT_PROP(FB_NODE, width)
#define FB_H      DT_PROP(FB_NODE, height)
#define FB_STRIDE DT_PROP(FB_NODE, stride)

BUILD_ASSERT(FB_W == 512 && FB_H == 342, "zsnake expects the 512x342 screen");
BUILD_ASSERT(SD_X0 / 8 + SNAKE_MAX_W < FB_STRIDE, "field fits between the side borders");
BUILD_ASSERT(SD_BORDER_BOTTOM + 2 <= FB_H, "field fits on the screen");

static inline uint8_t *fb_row(int y)
{
	return (uint8_t *)(FB_BASE + (uintptr_t)y * FB_STRIDE);
}

/* Head facing right: a round head with two eyes and an open mouth. */
static const char *const head_art[8] = {
	".#####..",
	"#######.",
	"###.####",
	"######..",
	"######..",
	"###.####",
	"#######.",
	".#####..",
};

/* Crashed head facing right: crosses for eyes. */
static const char *const dead_art[8] = {
	".#####..",
	"##.#.##.",
	"###.####",
	"##.#.##.",
	"#######.",
	"#.#.#.#.",
	"##.#.##.",
	".#####..",
};

/* Body segment: a rounded tile with a woven 1-bit pattern. */
static const char *const body_art[8] = {
	".######.",
	"##.##.##",
	"#.##.###",
	"###.##.#",
	"##.##.##",
	"#.##.###",
	"###.##.#",
	".######.",
};

/* Food: a little kite with a white cross spar and a tail bow. */
static const char *const food_art[8] = {
	"...#....",
	"..###...",
	".##.##..",
	"#######.",
	".##.##..",
	"..#.#...",
	"...#..#.",
	".....##.",
};

/* Bonus star (expires after SNAKE_BONUS_STEPS steps, blinks before). */
static const char *const bonus_art[8] = {
	"...#....",
	"...#....",
	"#######.",
	".#####..",
	"..###...",
	".##.##..",
	"#.....#.",
	"........",
};

static uint8_t sprites[SD_KINDS][8];

static void art_bits(const char *const art[8], uint8_t out[8])
{
	for (int r = 0; r < 8; r++) {
		uint8_t v = 0;

		for (int c = 0; c < 8; c++) {
			if (art[r][c] == '#') {
				v |= (uint8_t)(0x80u >> c);
			}
		}
		out[r] = v;
	}
}

static inline int bit(const uint8_t s[8], int r, int c)
{
	return (s[r] >> (7 - c)) & 1;
}

/* Directions of a right-facing sprite: RIGHT, DOWN (cw), LEFT (mirror), UP (ccw) */
static void rotations(const uint8_t right[8], uint8_t out[4][8])
{
	for (int r = 0; r < 8; r++) {
		uint8_t dn = 0, lf = 0, up = 0;

		for (int c = 0; c < 8; c++) {
			uint8_t m = (uint8_t)(0x80u >> c);

			if (bit(right, 7 - c, r)) {
				dn |= m;
			}
			if (bit(right, r, 7 - c)) {
				lf |= m;
			}
			if (bit(right, c, 7 - r)) {
				up |= m;
			}
		}
		out[SNAKE_RIGHT][r] = right[r];
		out[SNAKE_DOWN][r] = dn;
		out[SNAKE_LEFT][r] = lf;
		out[SNAKE_UP][r] = up;
	}
}

void sd_init(void)
{
	uint8_t tmp[8];

	memset(sprites[SD_EMPTY], 0, 8);
	art_bits(body_art, sprites[SD_BODY]);
	art_bits(food_art, sprites[SD_FOOD]);
	art_bits(bonus_art, sprites[SD_BONUS]);
	art_bits(head_art, tmp);
	rotations(tmp, sprites + SD_HEAD);
	art_bits(dead_art, tmp);
	rotations(tmp, sprites + SD_DEAD);
}

const uint8_t *sd_sprite(int kind)
{
	return sprites[kind];
}

void sd_cell(int x, int y, int kind)
{
	const uint8_t *s = sprites[kind];
	uint8_t *p = fb_row(SD_Y0 + y * SD_CELL) + SD_X0 / 8 + x;

	p[0 * FB_STRIDE] = s[0];
	p[1 * FB_STRIDE] = s[1];
	p[2 * FB_STRIDE] = s[2];
	p[3 * FB_STRIDE] = s[3];
	p[4 * FB_STRIDE] = s[4];
	p[5 * FB_STRIDE] = s[5];
	p[6 * FB_STRIDE] = s[6];
	p[7 * FB_STRIDE] = s[7];
}

void sd_clear_cells(void)
{
	for (int y = SD_Y0; y < SD_Y0 + SNAKE_MAX_H * SD_CELL; y++) {
		memset(fb_row(y) + SD_X0 / 8, 0, SNAKE_MAX_W);
	}
}

/*
 * Border: x 5..506, rows 21-22 and 337-338, columns 5-6 and 505-506.
 * Wrap mode: dashed (2 on, 2 off), the walls are open.
 */
void sd_field(bool wrap)
{
	uint8_t hb = wrap ? 0xCC : 0xFF;

	mt_cursor_show(false);
	mt_clear(); /* white screen, empty text shadow */
	for (int i = 0; i < 2; i++) {
		int rows[2] = {SD_BORDER_TOP + i, SD_BORDER_BOTTOM + i};

		for (int k = 0; k < 2; k++) {
			uint8_t *p = fb_row(rows[k]);

			memset(p + 1, hb, FB_STRIDE - 2);
			p[0] = 0x07 & hb;
			p[FB_STRIDE - 1] = 0xE0 & hb;
		}
	}
	for (int y = SD_BORDER_TOP + 2; y < SD_BORDER_BOTTOM; y++) {
		uint8_t *p = fb_row(y);

		if (!wrap || ((y - SD_BORDER_TOP) & 2) == 0) {
			p[0] |= 0x06;
			p[FB_STRIDE - 1] |= 0x60;
		}
	}
}
