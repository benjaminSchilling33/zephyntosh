/*
 * zpong drawing on the compact Mac frame buffer (512x342, 1 bit, 64 bytes
 * per row, MSB = leftmost pixel, 1 = black).
 *
 * Per frame only the kite (XOR, 16x16 at any x: three bytes per row with a
 * shift), the paddle rows that changed and, after a point, one score are
 * drawn. XOR makes erasing the kite exact even where it crosses the net.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>
#include <mac/mactext.h>

#include "pong_draw.h"

#define FB_NODE   DT_CHOSEN(mac_text_console)
#define FB_BASE   DT_REG_ADDR(FB_NODE)
#define FB_W      DT_PROP(FB_NODE, width)
#define FB_H      DT_PROP(FB_NODE, height)
#define FB_STRIDE DT_PROP(FB_NODE, stride)

BUILD_ASSERT(FB_W == PONG_W && FB_H == PONG_H, "zpong expects the 512x342 screen");
BUILD_ASSERT((PONG_PADDLE_X0 % 8) == 0 && (PONG_PADDLE_X1 % 8) == 0 && PONG_PADDLE_W == 8,
	     "paddles are one frame-buffer byte wide");
BUILD_ASSERT(PONG_KITE_W == 16, "the kite blit handles 16-pixel rows");

#define NBYTES (FB_STRIDE)

static inline uint8_t *fb_row(int y)
{
	return (uint8_t *)(FB_BASE + (uintptr_t)y * FB_STRIDE);
}

/*
 * The kite, our own pixel art after the kite in the Zephyr logo: a black
 * diamond with white spars (the cross bar above the middle) and a tail with
 * a bow, flying to the right. Two tail phases; the left-flying frames are
 * mirrored at init.
 */
static const char *const kite_art[2][PONG_KITE_H] = {
	{
		"..........#.....",
		".........###....",
		"........##.##...",
		".......###.###..",
		"......####.####.",
		".....#.........#",
		"......####.####.",
		".......###.###..",
		".......###.###..",
		"........##.##...",
		"........##.##...",
		".........#.#....",
		"..........#.....",
		".....##..#......",
		"......###.......",
		".....##.##......",
	},
	{
		"..........#.....",
		".........###....",
		"........##.##...",
		".......###.###..",
		"......####.####.",
		".....#.........#",
		"......####.####.",
		".......###.###..",
		".......###.###..",
		"........##.##...",
		"........##.##...",
		".........#.#....",
		"..........#.....",
		"..........#.....",
		".......##.#.....",
		"........###.....",
	},
};

/* [frame][row]: frames 0/1 fly right, 2/3 fly left */
static uint16_t kite[PONG_KITE_FRAMES][PONG_KITE_H];

/* 3x5 digits, one row per byte (bit 2 = left) */
static const uint8_t digit_font[10][5] = {
	{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
	{7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};

/* Score digits: font pixel = 8x6 screen pixels -> 24x30, byte aligned */
#define DIGIT_Y      4
#define DIGIT_PIX_H  6
#define DIGIT_ROWS   (5 * DIGIT_PIX_H)
#define SCORE_L_BYTE 22  /* left score: bytes 22..28 (tens 22-24, ones 26-28) */
#define SCORE_R_BYTE 35  /* right score: bytes 35..41 (tens/ones 35-37, 39-41) */

/* Net: 2 pixels wide in the middle (x 255, 256), 6 on / 6 off */
#define NET_BYTE     (PONG_W / 16 - 1)
#define NET_PERIOD   12
#define NET_ON       6

void pd_init(void)
{
	for (int f = 0; f < 2; f++) {
		for (int r = 0; r < PONG_KITE_H; r++) {
			uint16_t v = 0, m = 0;

			for (int c = 0; c < PONG_KITE_W; c++) {
				if (kite_art[f][r][c] == '#') {
					v |= (uint16_t)(0x8000u >> c);
					m |= (uint16_t)(1u << c);
				}
			}
			kite[f][r] = v;
			kite[f + 2][r] = m; /* mirrored */
		}
	}
}

static bool net_on(int y)
{
	return y >= PONG_TOP && y < PONG_BOTTOM && ((y - PONG_TOP) % NET_PERIOD) < NET_ON;
}

static void net_row(int y)
{
	if (net_on(y)) {
		uint8_t *p = fb_row(y) + NET_BYTE;

		p[0] |= 0x01;
		p[1] |= 0x80;
	}
}

static void fill_row(int y, uint8_t v)
{
	memset(fb_row(y), v, NBYTES);
}

void pd_field(void)
{
	mt_cursor_show(false);
	mt_clear(); /* white screen, empty text shadow (rows 1..340) */
	for (int i = 0; i < PONG_WALL_H; i++) {
		fill_row(PONG_TOP - 3 + i, 0xFF);
		fill_row(PONG_BOTTOM + 1 + i, 0xFF);
	}
	for (int y = PONG_TOP; y < PONG_BOTTOM; y++) {
		net_row(y);
	}
}

void pd_kite_xor(int x, int y, int frame)
{
	const uint16_t *spr = kite[frame];
	int bx = x >> 3; /* arithmetic shift = floor, also for x < 0 */
	unsigned int sh = (unsigned int)x & 7u;
	uint8_t *p;

	if (x <= -PONG_KITE_W || x >= PONG_W || y < 0 || y + PONG_KITE_H > PONG_H) {
		return;
	}
	p = fb_row(y);
	if (bx >= 0 && bx + 2 < NBYTES) {
		/* fast path: whole sprite on screen */
		p += bx;
		for (int r = 0; r < PONG_KITE_H; r++, p += FB_STRIDE) {
			uint32_t v = (uint32_t)spr[r] << (8u - sh);

			p[0] ^= (uint8_t)(v >> 16);
			p[1] ^= (uint8_t)(v >> 8);
			p[2] ^= (uint8_t)v;
		}
		return;
	}
	for (int r = 0; r < PONG_KITE_H; r++, p += FB_STRIDE) {
		uint32_t v = (uint32_t)spr[r] << (8u - sh);

		for (int i = 0; i < 3; i++) {
			int b = bx + i;

			if (b >= 0 && b < NBYTES) {
				p[b] ^= (uint8_t)(v >> (16 - 8 * i));
			}
		}
	}
}

/* XOR a sprite row into the delta window d (x relative to the window) */
static inline void delta_row(uint8_t *d, uint16_t bits, int x)
{
	uint32_t v = (uint32_t)bits << (8u - ((unsigned int)x & 7u));

	d += x >> 3;
	d[0] ^= (uint8_t)(v >> 16);
	d[1] ^= (uint8_t)(v >> 8);
	d[2] ^= (uint8_t)v;
}

#define MOVE_MAX 16 /* larger jumps (serve reset) use two plain XORs */
#define WIN      ((PONG_KITE_W + MOVE_MAX) / 8 + 2)
BUILD_ASSERT(WIN == 6, "pd_kite_move() writes 6 bytes per row");

void pd_kite_move(int ox, int oy, int of, int nx, int ny, int nf)
{
	const uint16_t *so = kite[of], *sn = kite[nf];
	int base, y0, y1, ro, rn;
	uint8_t *p;

	if (ox - nx > MOVE_MAX || nx - ox > MOVE_MAX || oy - ny > MOVE_MAX ||
	    ny - oy > MOVE_MAX) {
		pd_kite_xor(nx, ny, nf);
		pd_kite_xor(ox, oy, of);
		return;
	}
	base = MIN(ox, nx) >> 3;
	ro = ox - base * 8; /* 0..MOVE_MAX+7 */
	rn = nx - base * 8;
	y0 = MIN(oy, ny);
	y1 = MAX(oy, ny) + PONG_KITE_H;
	p = fb_row(y0);
	for (int y = y0; y < y1; y++, p += FB_STRIDE) {
		uint8_t d[WIN] = {0};

		if ((unsigned int)(y - oy) < PONG_KITE_H) {
			delta_row(d, so[y - oy], ro);
		}
		if ((unsigned int)(y - ny) < PONG_KITE_H) {
			delta_row(d, sn[y - ny], rn);
		}
		if (base >= 0 && base + WIN <= NBYTES) {
			uint8_t *q = p + base;

			/* one write per byte; XOR 0 leaves a byte as it is */
			q[0] ^= d[0];
			q[1] ^= d[1];
			q[2] ^= d[2];
			q[3] ^= d[3];
			q[4] ^= d[4];
			q[5] ^= d[5];
		} else {
			for (int i = 0; i < WIN; i++) {
				int bb = base + i;

				if (d[i] != 0 && bb >= 0 && bb < NBYTES) {
					p[bb] ^= d[i];
				}
			}
		}
	}
}

static void paddle_rows(int bx, int y0, int y1, uint8_t v)
{
	uint8_t *p;

	y0 = MAX(y0, PONG_TOP);
	y1 = MIN(y1, PONG_BOTTOM);
	p = fb_row(y0) + bx;
	for (int y = y0; y < y1; y++, p += FB_STRIDE) {
		*p = v;
	}
}

void pd_paddle(int x, int old_y, int new_y)
{
	int bx = x >> 3;

	if (old_y == new_y) {
		return;
	}
	if (old_y < 0 || old_y + PONG_PADDLE_H <= new_y || new_y + PONG_PADDLE_H <= old_y) {
		if (old_y >= 0) {
			paddle_rows(bx, old_y, old_y + PONG_PADDLE_H, 0x00);
		}
		paddle_rows(bx, new_y, new_y + PONG_PADDLE_H, 0xFF);
	} else if (new_y > old_y) {
		/* moved down: erase the top strip, add a bottom strip */
		paddle_rows(bx, old_y, new_y, 0x00);
		paddle_rows(bx, old_y + PONG_PADDLE_H, new_y + PONG_PADDLE_H, 0xFF);
	} else {
		paddle_rows(bx, new_y + PONG_PADDLE_H, old_y + PONG_PADDLE_H, 0x00);
		paddle_rows(bx, new_y, old_y, 0xFF);
	}
}

static void digit(int bx, int d)
{
	for (int r = 0; r < 5; r++) {
		uint8_t bits = digit_font[d][r];

		for (int k = 0; k < DIGIT_PIX_H; k++) {
			uint8_t *p = fb_row(DIGIT_Y + r * DIGIT_PIX_H + k) + bx;

			p[0] = (bits & 4) ? 0xFF : 0x00;
			p[1] = (bits & 2) ? 0xFF : 0x00;
			p[2] = (bits & 1) ? 0xFF : 0x00;
		}
	}
}

void pd_score(int player, int value)
{
	int b0 = player == 0 ? SCORE_L_BYTE : SCORE_R_BYTE;

	for (int y = DIGIT_Y; y < DIGIT_Y + DIGIT_ROWS; y++) {
		memset(fb_row(y) + b0, 0, 7);
	}
	value = CLAMP(value, 0, 99);
	if (value >= 10) {
		digit(b0, value / 10);
		digit(b0 + 4, value % 10);
	} else {
		/* single digit next to the net */
		digit(player == 0 ? b0 + 4 : b0, value);
	}
}

void pd_repair_rows(int y0, int y1, const int16_t py[2])
{
	static const int px[2] = {PONG_PADDLE_X0 / 8, PONG_PADDLE_X1 / 8};

	for (int y = MAX(y0, PONG_TOP); y < MIN(y1, PONG_BOTTOM); y++) {
		uint8_t *p = fb_row(y);

		net_row(y);
		for (int i = 0; i < 2; i++) {
			if (y >= py[i] && y < py[i] + PONG_PADDLE_H) {
				p[px[i]] = 0xFF;
			}
		}
	}
}
