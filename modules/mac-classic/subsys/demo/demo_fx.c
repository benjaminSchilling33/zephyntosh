/*
 * zdemo effects, one renderer per part of the timeline (<mac/demo.h>).
 *
 * The budget: in Snow the Mac gives a frame loop about 3 of the nominal
 * 7.83 MHz (interrupt load plus RAM shared with the video), so a full
 * screen of long stores costs ~28 ms and a full-screen copy ~50 ms. No
 * part clears or copies the whole screen per frame:
 *
 *  intro, vectors, credits  drawn into dd_back; only what changed is copied
 *                           (dirty boxes). Moving things are XORed (stars,
 *                           flying blocks) or sit in boxes that are cleared
 *                           (3D objects), static things are drawn once.
 *                           The second half of the intro copies pre-drawn
 *                           logo columns straight to the screen.
 *  rings                    two of four pre-shifted ring bitmaps (rows
 *                           doubled) XORed into the frame buffer
 *  rotozoom                 4x4-pixel cells; one texel offset table per
 *                           frame, a texel is an add and an indexed load
 *  twister                  rows in pairs: dither bar + a twister row from a
 *                           table of pre-drawn rows (angle x position x row)
 *  scroller                 4-pixel columns from a 1024-pixel ring strip in
 *                           four pre-shifted copies; glyphs are drawn into
 *                           the strip just before they scroll in; a column
 *                           writes only the rows it covers and the rows it
 *                           left
 *
 * Only the scroller and the credits show text; the other parts carry no
 * title or caption.
 *
 * Fades at the end of a part darken the frame in place (the animation stops
 * for those few hundred ms). Animation is a function of the part's local
 * time t (ms), so it runs at the same speed whatever the frame rate.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/sys/util.h>

#include "demo_draw.h"

static uint32_t seed = 0x40C3u;

/* --------------------------------------------------------- helpers --- */

static const uint32_t bit32[32] = {
	0x80000000u, 0x40000000u, 0x20000000u, 0x10000000u, 0x08000000u, 0x04000000u,
	0x02000000u, 0x01000000u, 0x00800000u, 0x00400000u, 0x00200000u, 0x00100000u,
	0x00080000u, 0x00040000u, 0x00020000u, 0x00010000u, 0x00008000u, 0x00004000u,
	0x00002000u, 0x00001000u, 0x00000800u, 0x00000400u, 0x00000200u, 0x00000100u,
	0x00000080u, 0x00000040u, 0x00000020u, 0x00000010u, 0x00000008u, 0x00000004u,
	0x00000002u, 0x00000001u,
};

static int text_x(const char *s, int sx)
{
	return (DEMO_W - dd_text_width(s, sx)) / 2;
}

/* static things drawn into dd_back this frame (copied once) */
static struct dd_dirty once;
/* boxes of moving opaque things: cleared and copied next frame again */
static struct dd_dirty obj_a, obj_b;
static struct dd_dirty *obj_prev = &obj_a, *obj_cur = &obj_b;

static void back_reset(void)
{
	dd_fill(dd_back, 0, DEMO_H, DD_BLACK);
	dd_fill(dd_screen(), 0, DEMO_H, DD_BLACK);
	once.n = 0;
	obj_a.n = 0;
	obj_b.n = 0;
}

/* XOR a w x h white box (w <= 32) at (x, y) into dd_back; box -> d */
static void xor_box(int x, int y, int w, int h, struct dd_dirty *d)
{
	int x1 = MIN(x + w, DEMO_W) - 1, y1 = MIN(y + h, DEMO_H);
	uint32_t *row;
	uint32_t m0, m1;

	x = MAX(x, 0);
	y = MAX(y, 0);
	if (x > x1 || y >= y1) {
		return;
	}
	m0 = dd_lmask[x & 31];
	m1 = dd_rmask[x1 & 31];
	row = dd_row(dd_back, y) + (x >> 5);
	if ((x >> 5) == (x1 >> 5)) {
		m0 &= m1;
		for (int yy = y; yy < y1; yy++, row += DD_LPR) {
			row[0] ^= m0;
		}
	} else {
		for (int yy = y; yy < y1; yy++, row += DD_LPR) {
			row[0] ^= m0;
			row[1] ^= m1;
		}
	}
	dd_dirty_add(d, x, y, x1 + 1, y1);
}

/* the frame is over: copy what changed, swap the box lists */
static void back_present(void)
{
	struct dd_dirty *t;
	bool done_p[DD_DIRTY_MAX], done_c[DD_DIRTY_MAX];

	memset(done_p, 0, (size_t)obj_prev->n);
	memset(done_c, 0, (size_t)obj_cur->n);
	/* a box of last frame that overlaps one of this frame: copy the union once */
	for (int i = 0; i < obj_cur->n; i++) {
		const struct dd_box *c = &obj_cur->b[i];

		for (int k = 0; k < obj_prev->n; k++) {
			const struct dd_box *o = &obj_prev->b[k];

			if (!done_p[k] && o->l0 < c->l1 && c->l0 < o->l1 && o->y0 < c->y1 &&
			    c->y0 < o->y1) {
				struct dd_box u = {MIN(o->l0, c->l0), MAX(o->l1, c->l1),
						   MIN(o->y0, c->y0), MAX(o->y1, c->y1)};

				dd_box_copy(dd_screen(), dd_back, &u);
				done_p[k] = done_c[i] = true;
				break;
			}
		}
	}
	for (int k = 0; k < obj_prev->n; k++) {
		if (!done_p[k]) {
			dd_box_copy(dd_screen(), dd_back, &obj_prev->b[k]);
		}
	}
	for (int i = 0; i < obj_cur->n; i++) {
		if (!done_c[i]) {
			dd_box_copy(dd_screen(), dd_back, &obj_cur->b[i]);
		}
	}
	dd_dirty_copy(dd_screen(), dd_back, &once);
	once.n = 0;
	t = obj_prev;
	obj_prev = obj_cur;
	obj_cur = t;
	obj_cur->n = 0;
}

/* end of a part: darken the screen in place (cumulative) */
static bool fade_out(uint32_t t, uint32_t len, uint32_t ms)
{
	if (t + ms < len) {
		return false;
	}
	dd_fade(dd_screen(), 0, DEMO_H, (int)((len - MIN(t, len)) * 12u / ms));
	return true;
}

/* ------------------------------------------------------- starfield --- */

#define N_STARS 90
static struct demo_star stars[N_STARS];
static int16_t star_off[N_STARS]; /* long index in dd_back, -1: none */
static uint32_t star_m[N_STARS];
static uint8_t star_rows[N_STARS];

static void stars_init(void)
{
	for (int i = 0; i < N_STARS; i++) {
		demo_star_reset(&stars[i], &seed, false);
		star_off[i] = -1;
	}
}

static void stars_erase(void)
{
	for (int i = 0; i < N_STARS; i++) {
		if (star_off[i] >= 0) {
			uint32_t *p = dd_back + star_off[i];

			p[0] ^= star_m[i];
			if (star_rows[i] > 1) {
				p[DD_LPR] ^= star_m[i];
			}
		}
	}
}

/* move, project and XOR the stars; keeps clear of rows >= ymax */
static void stars_draw(int dz, int cx, int cy, int ymax)
{
	demo_stars_step(stars, N_STARS, dz, &seed);
	for (int i = 0; i < N_STARS; i++) {
		int16_t sx, sy;
		bool big = stars[i].z < 300;

		star_off[i] = -1;
		if (!demo_project(stars[i].x, stars[i].y, stars[i].z, 0, 200, cx, cy, &sx, &sy) ||
		    (unsigned int)sx >= DEMO_W - 1 || (unsigned int)sy >= (unsigned int)ymax - 1) {
			continue;
		}
		if (big) {
			sx &= ~1; /* both pixels in one long */
		}
		star_off[i] = (int16_t)((sy << 4) + (sx >> 5));
		star_m[i] = big ? (bit32[sx & 31] | bit32[(sx & 31) + 1]) : bit32[sx & 31];
		star_rows[i] = big ? 2 : 1;
		dd_back[star_off[i]] ^= star_m[i];
		if (big) {
			dd_back[star_off[i] + DD_LPR] ^= star_m[i];
		}
	}
}

/* copy the longs of the stars (old and new positions are both needed) */
static void stars_present(const int16_t *old_off, const uint8_t *old_rows)
{
	uint32_t *s = dd_screen();

	for (int i = 0; i < N_STARS; i++) {
		int o = old_off[i];

		if (o >= 0) {
			s[o] = dd_back[o];
			if (old_rows[i] > 1) {
				s[o + DD_LPR] = dd_back[o + DD_LPR];
			}
		}
		o = star_off[i];
		if (o >= 0) {
			s[o] = dd_back[o];
			if (star_rows[i] > 1) {
				s[o + DD_LPR] = dd_back[o + DD_LPR];
			}
		}
	}
}

/* ---------------------------------------------------- logo blocks --- */

static struct demo_cell logo[DEMO_LOGO_MAX];
static int n_logo;

/* top-left of cell (gx, gy) for a logo centred at (cx, cy) with pitch p */
static inline int logo_x(int gx, int cx, int p)
{
	return cx + (int)MUL16(2 * gx - DEMO_LOGO_GRID_W, p) / 2;
}

static inline int logo_y(int gy, int cy, int p)
{
	return cy + (int)MUL16(2 * gy - DEMO_LOGO_ROWS, p) / 2;
}

/* one block: dither shadow (inside its own pitch) and the face */
static void logo_block(int x, int y, int p, int level, struct dd_dirty *d)
{
	dd_rect(dd_back, x + 3, y + 3, p - 4, p - 4, 4);
	dd_rect(dd_back, x, y, p - 2, p - 2, level);
	dd_dirty_add(d, x, y, x + p + 1, y + p + 1);
}

/* =========================================================== intro === */

#define LOGO_CX  256
#define LOGO_CY  171  /* the logo sits in the middle of the screen */
#define LOGO_P   16
#define FLY_MS   1800
#define INTRO_T0 400  /* the first block starts */
#define SWEEP_T  5300 /* every block has landed: the logo starts to swing */

/* start point, box drawn last (XOR), state */
static int16_t blk_sx[DEMO_LOGO_MAX], blk_sy[DEMO_LOGO_MAX], blk_delay[DEMO_LOGO_MAX];
static int16_t blk_bx[DEMO_LOGO_MAX], blk_by[DEMO_LOGO_MAX], blk_bs[DEMO_LOGO_MAX];
static bool blk_drawn[DEMO_LOGO_MAX], blk_landed[DEMO_LOGO_MAX];
static int n_landed;
static bool wave_on, wave_built;
static void wave_build(void);

static void intro_enter(void)
{
	back_reset();
	for (int i = 0; i < n_logo; i++) {
		uint32_t r = demo_rand(&seed);

		blk_sx[i] = (int16_t)(r % DEMO_W);
		blk_sy[i] = (int16_t)((r >> 12) % DEMO_H);
		blk_delay[i] = (int16_t)(i * 40 + (int)((r >> 24) & 255));
		blk_drawn[i] = false;
		blk_landed[i] = false;
	}
	n_landed = 0;
	wave_on = false;
	if (!wave_built) {
		wave_build(); /* 0.3 s, before the first frame */
	}
}

/* type the first n characters of s (only the new ones are drawn) */
static void type_text(const char *s, int *shown, int n, int x, int y, int sx)
{
	n = CLAMP(n, 0, (int)strlen(s));
	if (n > *shown) {
		int cx = x + (int)MUL16(*shown, 6 * sx);

		dd_text(dd_back, cx, y, s + *shown, n - *shown, sx, sx, true);
		dd_dirty_add(&once, cx, y, cx + (int)MUL16(n - *shown, 6 * sx), y + 10 * sx);
		*shown = n;
	}
}

static void intro_logo(uint32_t t)
{
	int32_t tb = (int32_t)t - INTRO_T0;
	uint16_t inv = demo_ease_inv(FLY_MS);

	/* 1. take the flying blocks and pixels off (XOR) */
	for (int i = 0; i < n_logo; i++) {
		if (blk_drawn[i]) {
			xor_box(blk_bx[i], blk_by[i], blk_bs[i], blk_bs[i], obj_cur);
			blk_drawn[i] = false;
		}
	}
	/* 2. move, land the blocks that arrived (drawn once, opaque), XOR the rest on */
	for (int i = 0; i < n_logo; i++) {
		int e, tx, ty, sx = blk_sx[i], sy = blk_sy[i];

		if (blk_landed[i]) {
			continue;
		}
		e = demo_ease_out_inv(tb - blk_delay[i], FLY_MS, inv);
		tx = logo_x(logo[i].gx, LOGO_CX, LOGO_P);
		ty = logo_y(logo[i].gy, LOGO_CY, LOGO_P);
		if (e >= 4096) {
			logo_block(tx, ty, LOGO_P, 16, &once);
			blk_landed[i] = true;
			n_landed++;
			continue;
		}
		if (e == 0) {
			/* waiting: a twinkling pixel at the start */
			if ((demo_rand(&seed) & 3) == 0) {
				continue;
			}
			blk_bx[i] = (int16_t)sx;
			blk_by[i] = (int16_t)sy;
			blk_bs[i] = 2;
		} else {
			blk_bx[i] = (int16_t)(sx + (int)(MUL16(tx - sx, e >> 1) >> 11));
			blk_by[i] = (int16_t)(sy + (int)(MUL16(ty - sy, e >> 1) >> 11));
			blk_bs[i] = (int16_t)(2 + (int)(MUL16(LOGO_P - 4, e) >> 12));
		}
		xor_box(blk_bx[i], blk_by[i], blk_bs[i], blk_bs[i], obj_cur);
		blk_drawn[i] = true;
	}
	/* XORed boxes: copy where they were and where they are (both in obj_cur) */
	dd_dirty_copy(dd_screen(), dd_back, obj_cur);
	dd_dirty_copy(dd_screen(), dd_back, &once);
	once.n = 0;
	obj_cur->n = 0;
}

/*
 * Second half of the intro: the logo swings. A sine wave runs through its
 * columns, a light sweep changes their grey level, and stars fly past.
 *
 * All blocks of a logo column move together, so a column is one strip of
 * 16 x 112 pixels. Every column has WAVE_LV pre-drawn strips (one per grey
 * level, with black rows above and below). A frame copies, for every column
 * that moved or changed its level, WAVE_REG rows of the right strip from the
 * right offset straight to the screen: two bytes per row (the columns start
 * on an odd byte), no erase, no back buffer, no flicker.
 *
 * The stars are XORed into the screen. A star inside a column that was
 * just copied is gone already; every other star is taken off and put on
 * again at once.
 */
#define WAVE_AMP   20                                  /* pixels up and down */
#define WAVE_LV    4
#define WAVE_ROWS  (DEMO_LOGO_ROWS * LOGO_P)           /* 112 */
#define WAVE_REG   (WAVE_ROWS + 2 * WAVE_AMP)          /* rows copied per column */
#define WAVE_SROWS (WAVE_ROWS + 4 * WAVE_AMP)          /* rows of a strip */
#define WAVE_X0    (LOGO_CX - DEMO_LOGO_GRID_W * LOGO_P / 2)
#define WAVE_Y0    (LOGO_CY - DEMO_LOGO_ROWS * LOGO_P / 2 - WAVE_AMP)

BUILD_ASSERT(LOGO_P == 16 && WAVE_X0 % 8 == 0, "a logo column is two whole bytes");
BUILD_ASSERT(WAVE_Y0 >= 0 && WAVE_Y0 + WAVE_REG <= DEMO_H, "the swinging logo stays on the screen");

static const uint8_t wave_level[WAVE_LV] = {7, 10, 13, 16};
static uint8_t wave_strip[DEMO_LOGO_GRID_W][WAVE_LV][WAVE_SROWS * 2];
static bool wave_col[DEMO_LOGO_GRID_W];   /* the column has blocks */
static int8_t wave_dy[DEMO_LOGO_GRID_W];  /* as on the screen; 127: not drawn yet */
static int8_t wave_lv[DEMO_LOGO_GRID_W];
static uint32_t wave_last_t, wave_t0;
/* the stars on the screen: long index (-1: none), mask, rows, position */
static int16_t ws_off[N_STARS], ws_x[N_STARS], ws_y[N_STARS];
static uint32_t ws_m[N_STARS];
static uint8_t ws_rows[N_STARS];

/* the strips: the same block as logo_block() draws, the dither fixed to the block */
static void wave_build(void)
{
	memset(wave_strip, 0xff, sizeof(wave_strip)); /* 1 = black */
	memset(wave_col, 0, sizeof(wave_col));
	for (int i = 0; i < n_logo; i++) {
		int c = logo[i].gx;

		wave_col[c] = true;
		for (int k = 0; k < WAVE_LV; k++) {
			uint8_t *d = &wave_strip[c][k][(2 * WAVE_AMP + logo[i].gy * LOGO_P) * 2];

			for (int r = 0; r < LOGO_P - 1; r++, d += 2) {
				uint16_t face = (uint16_t)(dd_pat[wave_level[k]][r & 3] >> 16);
				uint16_t shade = (uint16_t)(dd_pat[4][r & 3] >> 16);
				uint16_t w = 0xFFFFu;

				if (r < LOGO_P - 2) {
					w = (w & ~0xFFFCu) | (face & 0xFFFCu); /* 14 pixels */
					if (r >= 3) {
						/* the shadow's right edge */
						w = (w & ~0x0002u) | (shade & 0x0002u);
					}
				} else {
					/* the shadow's bottom row */
					w = (w & ~0x1FFEu) | (shade & 0x1FFEu);
				}
				d[0] = (uint8_t)(w >> 8);
				d[1] = (uint8_t)w;
			}
		}
	}
	wave_built = true;
}

/* is screen pixel (x, y) inside a column that this frame copied? */
static inline bool wave_copied(const bool *copied, int x, int y)
{
	unsigned int c = (unsigned int)(x - WAVE_X0) >> 4;

	return x >= WAVE_X0 && c < DEMO_LOGO_GRID_W && copied[c] && y >= WAVE_Y0 &&
	       y < WAVE_Y0 + WAVE_REG;
}

static void intro_wave(uint32_t t)
{
	uint8_t *scr = (uint8_t *)dd_screen() + WAVE_Y0 * DD_LPR * 4 + WAVE_X0 / 8;
	uint32_t *scr32 = dd_screen();
	int amp, dt = (int)MIN(t - wave_last_t, 200u);
	bool copied[DEMO_LOGO_GRID_W];

	if (!wave_on) {
		wave_on = true;
		wave_t0 = t;
		memset(wave_dy, 127, sizeof(wave_dy));
		memset(ws_off, 0xff, sizeof(ws_off)); /* -1 */
		stars_init();
		dt = 0;
	}
	wave_last_t = t;
	amp = MIN((int)(t - wave_t0) / 48, WAVE_AMP); /* grows in the first second */

	/* 1. the columns that moved or changed their level */
	for (int c = 0; c < DEMO_LOGO_GRID_W; c++) {
		int dy, lvl, k;

		copied[c] = false;
		if (!wave_col[c]) {
			continue;
		}
		dy = fsin(c * 20 - (int)(t / 3), amp);
		lvl = 11 + fsin(c * 24 - (int)(t / 2), 6);
		k = lvl <= 7 ? 0 : lvl <= 10 ? 1 : lvl <= 13 ? 2 : 3;
		if (dy != wave_dy[c] || k != wave_lv[c]) {
			const uint8_t *src = &wave_strip[c][k][(WAVE_AMP - dy) * 2];
			uint8_t *dst = scr + c * 2;

			for (int r = WAVE_REG / 4; r > 0; r--) {
				dst[0] = src[0];
				dst[1] = src[1];
				dst[DD_LPR * 4] = src[2];
				dst[DD_LPR * 4 + 1] = src[3];
				dst[DD_LPR * 8] = src[4];
				dst[DD_LPR * 8 + 1] = src[5];
				dst[DD_LPR * 12] = src[6];
				dst[DD_LPR * 12 + 1] = src[7];
				src += 8;
				dst += DD_LPR * 16;
			}
			wave_dy[c] = (int8_t)dy;
			wave_lv[c] = (int8_t)k;
			copied[c] = true;
		}
	}

	/* 2. the stars: off where a copy did not take them off, then on */
	demo_stars_step(stars, N_STARS, 1 + dt / 4, &seed);
	for (int i = 0; i < N_STARS; i++) {
		int16_t sx, sy;
		bool big = stars[i].z < 300;

		if (ws_off[i] >= 0) {
			for (int r = 0; r < ws_rows[i]; r++) {
				if (!wave_copied(copied, ws_x[i], ws_y[i] + r)) {
					scr32[ws_off[i] + r * DD_LPR] ^= ws_m[i];
				}
			}
		}
		ws_off[i] = -1;
		if (!demo_project(stars[i].x, stars[i].y, stars[i].z, 0, 200, 256, 171, &sx, &sy) ||
		    (unsigned int)sx >= DEMO_W - 1 || (unsigned int)sy >= DEMO_H - 1) {
			continue;
		}
		if (big) {
			sx &= ~1; /* both pixels in one long */
		}
		ws_x[i] = sx;
		ws_y[i] = sy;
		ws_off[i] = (int16_t)((sy << 4) + (sx >> 5));
		ws_m[i] = big ? (bit32[sx & 31] | bit32[(sx & 31) + 1]) : bit32[sx & 31];
		ws_rows[i] = big ? 2 : 1;
		for (int r = 0; r < ws_rows[i]; r++) {
			scr32[ws_off[i] + r * DD_LPR] ^= ws_m[i];
		}
	}
}

BUILD_ASSERT(WAVE_REG % 4 == 0, "the column copy is unrolled four times");

static void intro_frame(uint32_t t, uint32_t len)
{
	if (fade_out(t, len, 900)) {
		return;
	}
	if (t >= SWEEP_T && n_landed == n_logo) {
		intro_wave(t);
	} else {
		intro_logo(t);
	}
}

/* ========================================================= vectors === */

struct model {
	const int16_t (*v)[3];
	int nv;
	const uint8_t (*f)[4]; /* faces: 3 or 4 vertex indices; [3] = 0xFF for a triangle */
	int nf;
};

/* faces run clockwise on the screen when seen from outside */
static const int16_t cube_v[8][3] = {
	{-50, -50, -50}, {50, -50, -50}, {50, 50, -50}, {-50, 50, -50},
	{-50, -50, 50},  {50, -50, 50},  {50, 50, 50},  {-50, 50, 50},
};
static const uint8_t cube_f[6][4] = {
	{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 5, 1, 0}, {3, 2, 6, 7}, {1, 5, 6, 2}, {4, 0, 3, 7},
};

/* the kite: a flat double pyramid over a diamond with the spar above the middle */
static const int16_t kite_v[6][3] = {
	{0, -105, 0}, {66, -25, 0}, {0, 110, 0}, {-66, -25, 0}, {0, -18, -26}, {0, -18, 26},
};
static const uint8_t kite_f[8][4] = {
	{0, 1, 4, 0xFF}, {1, 2, 4, 0xFF}, {2, 3, 4, 0xFF}, {3, 0, 4, 0xFF},
	{1, 0, 5, 0xFF}, {2, 1, 5, 0xFF}, {3, 2, 5, 0xFF}, {0, 3, 5, 0xFF},
};

static const struct model models[2] = {
	{cube_v, 8, cube_f, 6},
	{kite_v, 6, kite_f, 8},
};

#define MAX_V 8
#define MAX_F 8
static int16_t model_n[2][MAX_F][3]; /* outward unit normals, Q14 */

static void normals_init(void)
{
	for (int m = 0; m < 2; m++) {
		const struct model *md = &models[m];

		for (int f = 0; f < md->nf; f++) {
			const int16_t *a = md->v[md->f[f][0]], *b = md->v[md->f[f][1]],
				      *c = md->v[md->f[f][2]];
			int32_t ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
			int32_t vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
			/* outward = -(u x v) in our y-down camera space */
			int32_t nx = -(uy * vz - uz * vy), ny = -(uz * vx - ux * vz),
				nz = -(ux * vy - uy * vx);
			uint32_t len = demo_isqrt((uint32_t)(nx * nx + ny * ny + nz * nz));

			if (len == 0) {
				len = 1;
			}
			model_n[m][f][0] = (int16_t)(nx * DEMO_ONE / (int32_t)len);
			model_n[m][f][1] = (int16_t)(ny * DEMO_ONE / (int32_t)len);
			model_n[m][f][2] = (int16_t)(nz * DEMO_ONE / (int32_t)len);
		}
	}
}

/* light towards the upper left, in front */
static const int16_t light[3] = {-4915, -8192, -13271};

/* Draw model m into dd_back; its bounding box goes to obj_cur. */
static void model_draw(int m, const struct demo_mat *rot, int scale, int cx, int cy, int dist,
		       bool edges, uint32_t t)
{
	const struct model *md = &models[m];
	int16_t sv[MAX_V][2];
	int bx0 = DEMO_W, by0 = DEMO_H, bx1 = 0, by1 = 0;

	for (int i = 0; i < md->nv; i++) {
		int16_t v[3], r[3];

		for (int k = 0; k < 3; k++) {
			v[k] = (int16_t)(MUL16(md->v[i][k], scale) >> 8);
		}
		demo_mat_apply(rot, v, r);
		if (!demo_project(r[0], r[1], r[2], dist, 300, cx, cy, &sv[i][0], &sv[i][1])) {
			return;
		}
		bx0 = MIN(bx0, sv[i][0]);
		bx1 = MAX(bx1, sv[i][0]);
		by0 = MIN(by0, sv[i][1]);
		by1 = MAX(by1, sv[i][1]);
	}
	for (int f = 0; f < md->nf; f++) {
		const uint8_t *fi = md->f[f];
		int n = fi[3] == 0xFF ? 3 : 4;
		int16_t xy[8], nr[3];
		int32_t dot;

		if (demo_cross_z(sv[fi[0]][0], sv[fi[0]][1], sv[fi[1]][0], sv[fi[1]][1],
				 sv[fi[2]][0], sv[fi[2]][1]) <= 0) {
			continue; /* back face */
		}
		demo_mat_apply(rot, model_n[m][f], nr);
		dot = (MUL16(nr[0], light[0]) + MUL16(nr[1], light[1]) + MUL16(nr[2], light[2])) >>
		      DEMO_Q;
		for (int k = 0; k < n; k++) {
			xy[2 * k] = sv[fi[k]][0];
			xy[2 * k + 1] = sv[fi[k]][1];
		}
		dd_poly(dd_back, xy, n, demo_shade((int)-dot, 2));
		if (edges) {
			for (int k = 0; k < n; k++) {
				int j = (k + 1) % n;

				dd_line(dd_back, xy[2 * k], xy[2 * k + 1], xy[2 * j], xy[2 * j + 1],
					true);
			}
		}
	}
	if (m == 1) {
		/* the kite's tail: a wavy line with bows, in 3D */
		int px = sv[2][0], py = sv[2][1];

		for (int i = 1; i <= 7; i++) {
			int16_t v[3] = {(int16_t)(MUL16(fsin(i * 90 + (int)(t / 4), 14 + 3 * i), scale) >> 8),
					(int16_t)(MUL16(110 + i * 20, scale) >> 8),
					(int16_t)(MUL16(fcos(i * 70 + (int)(t / 5), 10), scale) >> 8)};
			int16_t r[3], sx, sy;

			demo_mat_apply(rot, v, r);
			if (!demo_project(r[0], r[1], r[2], dist, 300, cx, cy, &sx, &sy)) {
				break;
			}
			dd_line(dd_back, px, py, sx, sy, true);
			if (i & 1) {
				dd_line(dd_back, sx - 5, sy - 3, sx + 5, sy + 3, true);
				dd_line(dd_back, sx - 5, sy + 3, sx + 5, sy - 3, true);
			}
			bx0 = MIN(bx0, sx - 5);
			bx1 = MAX(bx1, sx + 5);
			by0 = MIN(by0, sy - 3);
			by1 = MAX(by1, sy + 3);
			px = sx;
			py = sy;
		}
	}
	dd_dirty_add(obj_cur, bx0 - 1, by0 - 1, bx1 + 2, by1 + 2);
}

static uint32_t vec_last_t;
static void vectors_enter(void)
{
	back_reset();
	stars_init();
	vec_last_t = 0;
}

static void vectors_frame(uint32_t t, uint32_t len)
{
	struct demo_mat rot;
	int dt = (int)MIN(t - vec_last_t, 200u);
	int cx = 256 + fsin((int)(t / 9), 90), cy = 160 + fsin((int)(t / 13), 30);
	int half = (int)len / 2;
	int m, scale;

	if (fade_out(t, len, 900)) {
		return;
	}
	vec_last_t = t;
	stars_erase();
	dd_dirty_fill(dd_back, obj_prev, DD_BLACK);

	/* cube for the first half, then the kite; shrink / grow at the switch */
	if ((int)t < half) {
		m = 0;
		scale = 256 - ((demo_smooth((int)t - (half - 600), 600) * 256) >> 12);
		scale = MIN(scale, (demo_ease_out((int)t, 1200) * 256) >> 12);
	} else {
		m = 1;
		scale = (demo_ease_out((int)t - half, 900) * 256) >> 12;
	}
	demo_mat_rot(&rot, (int)(t / 6), (int)(t / 4), m == 0 ? (int)(t / 10) : fsin((int)(t / 8), 60));
	if (scale > 4) {
		model_draw(m, &rot, scale, cx, cy, 320, false, t);
	}
	stars_draw(1 + dt / 3, 256, 171, DEMO_H);
	/* stars: old and new longs; boxes: last frame's and this frame's */
	{
		static int16_t old_off[N_STARS];
		static uint8_t old_rows[N_STARS];

		back_present();
		stars_present(old_off, old_rows);
		memcpy(old_off, star_off, sizeof(old_off));
		memcpy(old_rows, star_rows, sizeof(old_rows));
	}
}

/* =========================================================== rings === */

#define RING_RW    11                   /* ring width, pixels */
#define RING_LPR   25                   /* 800 pixels: 768 used + one guard long */
#define RING_WPX   768
#define RING_ROWS  DEMO_H               /* screen rows drawn by the effect: all */
#define RING_PAIRS (RING_ROWS / 2)
#define RING_H2    (RING_PAIRS + 80)    /* bitmap rows (one per screen row pair) */
#define RING_CX    384
#define RING_CY2   125                  /* centre row of the bitmap */

/* 4 copies, copy k shifted left by 4k pixels, rows = screen row pairs: 96 KB */
static uint32_t ring_bm[4][RING_H2 * RING_LPR];

static void bits_set(uint32_t *row, int x0, int x1)
{
	while (x0 < x1) {
		int l = x0 >> 5, s = x0 & 31, e = MIN(x1, (l + 1) << 5) - 1;
		uint32_t m = dd_lmask[s] & dd_rmask[e & 31];

		row[l] |= m;
		x0 = e + 1;
	}
}

/* one bitmap row (and its mirror image below the centre) in all copies */
static void rings_row(int j)
{
	int16_t tog[160];
	uint32_t *row = &ring_bm[0][j * RING_LPR];
	int n = demo_ring_row(2 * j, RING_WPX + 32, RING_CX, 2 * RING_CY2, RING_RW, tog,
			      ARRAY_SIZE(tog));
	int c = tog[0], x = 0, jm = 2 * RING_CY2 - j;

	memset(row, 0, RING_LPR * 4);
	for (int i = 1; i <= n + 1; i++) {
		int xe = i <= n ? tog[i] : RING_WPX + 32;

		if (c) {
			bits_set(row, x, xe);
		}
		c ^= 1;
		x = xe;
	}
	for (int k = 1; k < 4; k++) {
		uint32_t *d = &ring_bm[k][j * RING_LPR];
		int s = 4 * k;

		for (int l = 0; l < RING_LPR; l++) {
			d[l] = (row[l] << s) | (l + 1 < RING_LPR ? row[l + 1] >> (32 - s) : 0);
		}
	}
	if (jm != j && jm < RING_H2) {
		for (int k = 0; k < 4; k++) {
			memcpy(&ring_bm[k][jm * RING_LPR], &ring_bm[k][j * RING_LPR], RING_LPR * 4);
		}
	}
}

static const uint32_t *ring_src(int cx, int cy)
{
	int ox = RING_CX - cx, j = RING_CY2 - (cy >> 1);
	const uint32_t *row = &ring_bm[(ox & 15) >> 2][j * RING_LPR];

	/* 68000: a long may start at any even address */
	return (const uint32_t *)((const uint16_t *)row + (ox >> 4));
}

BUILD_ASSERT(RING_ROWS % 2 == 0, "rings_frame() draws rows in pairs");
/* the centres move 76 rows up and down around row 171 (rings_frame()) */
BUILD_ASSERT(RING_CY2 - ((171 + 76) >> 1) >= 0 &&
	     RING_CY2 - ((171 - 76) >> 1) + RING_PAIRS <= RING_H2,
	     "the ring bitmap covers every position of the centres");

#define ROW16X(stmt)                                                                        \
	do {                                                                                \
		stmt; stmt; stmt; stmt; stmt; stmt; stmt; stmt;                             \
		stmt; stmt; stmt; stmt; stmt; stmt; stmt; stmt;                             \
	} while (0)

static void rings_frame(uint32_t t, uint32_t len)
{
	int fade = demo_fade_level(t, len, 600, 800);
	int cx1 = 256 + fsin((int)(t / 7), 118), cy1 = 171 + fcos((int)(t / 11), 76);
	int cx2 = 256 + fcos((int)(t / 9) + 300, 118), cy2 = 171 + fsin((int)(t / 6), 76);
	const uint32_t *a = ring_src(cx1, cy1), *c = ring_src(cx2, cy2);
	uint32_t *d = dd_screen();

	for (int j = 0; j < RING_PAIRS; j++) {
		uint32_t *d2 = d + DD_LPR;

		if (fade >= 16) {
			ROW16X({
				uint32_t v = *a++ ^ *c++;

				*d++ = v;
				*d2++ = v;
			});
		} else {
			uint32_t f0 = dd_pat[fade][0], f1 = dd_pat[fade][2];

			ROW16X({
				uint32_t v = *a++ ^ *c++;

				*d++ = v | f0;
				*d2++ = v | f1;
			});
		}
		a += RING_LPR - DD_LPR;
		c += RING_LPR - DD_LPR;
		d += DD_LPR;
	}
}

/* ======================================================== rotozoom === */

#define ROTO_X0    96  /* window: 320 x 224 pixels = 80 x 56 cells of 4x4 */
#define ROTO_Y0    59
#define ROTO_BYTES 40
#define ROTO_CW    (ROTO_BYTES * 2)
#define ROTO_CH    56

/* texture: 256 x 256 texels, one byte each, pre-masked for the left and
 * the right nibble of a screen byte */
static uint8_t tex_h[65536], tex_l[65536];

/* one texture row: checker squares of 32 with thin lines along their edges */
static void roto_row(int v)
{
	uint8_t row[256];

	for (int u = 0; u < 256; u += 32) {
		memset(&row[u], (((u >> 5) ^ (v >> 5)) & 1) ? 0xFF : 0x00, 32);
		row[u] ^= 0xFF;
	}
	if ((v & 31) == 0) {
		for (int u = 0; u < 256; u++) {
			row[u] ^= 0xFF;
		}
	}
	for (int u = 0; u < 256; u++) {
		tex_h[(v << 8) | u] = row[u] & 0xF0;
		tex_l[(v << 8) | u] = row[u] & 0x0F;
	}
}

static void roto_enter(void)
{
	dd_fill(dd_screen(), 0, DEMO_H, DD_BLACK);
}

static void roto_frame(uint32_t t, uint32_t len)
{
	struct demo_roto r;
	uint16_t off[ROTO_CW];
	uint32_t line[ROTO_BYTES / 4];
	const uint8_t *th = tex_h + 32768, *tl = tex_l + 32768;
	int fade = demo_fade_level(t, len, 500, 700);
	uint32_t *scr = dd_screen() + ROTO_Y0 * DD_LPR + ROTO_X0 / 32;
	int32_t fu = 0x8000, fv = 0x8000, ur, vr;

	demo_roto_at(t, ROTO_CW, ROTO_CH, &r);
	/* texel offsets along a row (the same for every row: start fraction 0.5) */
	for (int i = 0; i < ROTO_CW; i++, fu += r.dux, fv += r.dvx) {
		off[i] = (uint16_t)(((fv >> 16) << 8) + (fu >> 16));
	}
	ur = r.u0;
	vr = r.v0;
	for (int row = 0; row < ROTO_CH; row++, ur += r.duy, vr += r.dvy) {
		/* the 16-bit sum wraps u into v at the edge: a 1-texel seam, invisible */
		uint16_t base = (uint16_t)((((vr >> 16) & 0xFF) << 8) | ((ur >> 16) & 0xFF));
		const uint16_t *o = off;
		uint8_t *lp = (uint8_t *)line;
		uint32_t *d = scr + row * 4 * DD_LPR;

		/* th + 32768 indexed by a signed 16-bit offset: the texture with its
		 * halves swapped, which is the same texture moved by 128 rows */
		for (int bx = 0; bx < ROTO_BYTES; bx += 4) {
			lp[0] = th[(int16_t)(base + o[0])] | tl[(int16_t)(base + o[1])];
			lp[1] = th[(int16_t)(base + o[2])] | tl[(int16_t)(base + o[3])];
			lp[2] = th[(int16_t)(base + o[4])] | tl[(int16_t)(base + o[5])];
			lp[3] = th[(int16_t)(base + o[6])] | tl[(int16_t)(base + o[7])];
			lp += 4;
			o += 8;
		}
		if (fade >= 16) {
			for (int k = 0; k < 4; k++, d += DD_LPR) {
				const uint32_t *s = line;
				uint32_t *p = d;

				for (int l = 0; l < ROTO_BYTES / 4; l += 2) {
					*p++ = *s++;
					*p++ = *s++;
				}
			}
		} else {
			for (int k = 0; k < 4; k++, d += DD_LPR) {
				uint32_t f = dd_pat[fade][k];

				for (int l = 0; l < ROTO_BYTES / 4; l++) {
					d[l] = line[l] | f;
				}
			}
		}
	}
}

/* ========================================================= twister === */

#define TW_R     44  /* half width of the bar */
#define TW_ANG   128 /* table steps for a quarter turn */
#define TW_SHIFT 8   /* positions: 4 pixels apart */
#define TW_L     6   /* longs per table row (192 pixels) */
#define TW_C     96  /* bar centre in a table row (shift 0) */
BUILD_ASSERT(TW_C - (TW_R * 23170 >> 14) >= 0 && TW_C + (TW_R * 23170 >> 14) + 28 < TW_L * 32,
	     "the bar fits the table rows at every shift");
BUILD_ASSERT(TW_L == 6, "twister_frame() unrolls TW_L longs");

/* pixels [angle][shift][dither row][long] and inverted masks [angle][shift][long] */
static uint32_t tw_pix[TW_ANG][TW_SHIFT][4][TW_L];
static uint32_t tw_msk[TW_ANG][TW_SHIFT][TW_L];

static void tw_row_span(uint32_t *row, int x0, int x1, uint32_t pat)
{
	x0 = MAX(x0, 0);
	x1 = MIN(x1, TW_L * 32);
	for (int x = x0; x < x1;) {
		int l = x >> 5, e = MIN(x1, (l + 1) << 5) - 1;
		uint32_t m = dd_lmask[x & 31] & dd_rmask[e & 31];

		row[l] = (row[l] & ~m) | (pat & m);
		x = e + 1;
	}
}

/* shift a table row right by sh (0..31) pixels into dst */
static void tw_shift(uint32_t *dst, const uint32_t *src, int sh)
{
	dst[0] = src[0] >> sh;
	for (int l = 1; l < TW_L; l++) {
		dst[l] = sh ? (src[l] >> sh) | (src[l - 1] << (32 - sh)) : src[l];
	}
}

/* all positions and dither rows of one angle: drawn at shift 0, then shifted */
static void twister_angle(int ai)
{
	int16_t x[4];
	uint32_t msk[TW_L], pix[4][TW_L];
	/* angle ai of a quarter turn */
	int a = ai * (DEMO_ANG / 4) / TW_ANG, rs = (TW_R * 23170) >> DEMO_Q;

	for (int i = 0; i < 4; i++) {
		x[i] = (int16_t)fsin(a + i * (DEMO_ANG / 4), rs);
	}
	memset(msk, 0, sizeof(msk));
	memset(pix, 0, sizeof(pix));
	for (int f = 0; f < 4; f++) {
		int xa = TW_C + x[f], xb = TW_C + x[(f + 1) & 3];

		if (xb > xa) {
			int lvl = demo_twist_face_level(xb - xa, TW_R);

			/* the black line between two faces is part of the mask */
			tw_row_span(msk, xa, xb, 0xFFFFFFFFu);
			for (int r = 0; r < 4; r++) {
				tw_row_span(pix[r], xa + 1, xb, dd_pat[lvl][r]);
				tw_row_span(pix[r], xa, xa + 1, DD_BLACK);
			}
		}
	}
	for (int s = 0; s < TW_SHIFT; s++) {
		tw_shift(tw_msk[ai][s], msk, 4 * s);
		for (int l = 0; l < TW_L; l++) {
			tw_msk[ai][s][l] = ~tw_msk[ai][s][l]; /* stored inverted */
		}
		for (int r = 0; r < 4; r++) {
			/* shifts are multiples of 4: the dither stays on the screen grid */
			tw_shift(tw_pix[ai][s][r], pix[r], 4 * s);
		}
	}
}

/* what each row pair shows now: bar level and twister long, -1: unknown */
static int8_t tw_lvl[DEMO_H / 2], tw_l0[DEMO_H / 2];

static void twister_enter(void)
{
	memset(tw_lvl, -1, sizeof(tw_lvl));
	memset(tw_l0, -1, sizeof(tw_l0));
}

static void twister_frame(uint32_t t, uint32_t len)
{
	int fade = demo_fade_level(t, len, 600, 800);
	int bar_y[3], lvl_y[DEMO_H / 2 + 1];
	uint32_t *p = dd_screen();
	int twist = fsin((int)(t / 11), 300); /* how much the bar turns along y */
	int tb = (int)(t / 5);

	for (int i = 0; i < 3; i++) {
		bar_y[i] = 171 + fsin((int)(t / (5 + 2 * i)) + i * 341, 150);
	}
	/* bar brightness per row pair */
	for (int j = 0; j <= DEMO_H / 2; j++) {
		lvl_y[j] = 1;
	}
	for (int i = 0; i < 3; i++) {
		for (int d = -29; d < 30; d += 2) {
			int j = (bar_y[i] + d) >> 1;

			if ((unsigned int)j <= DEMO_H / 2) {
				int l = 13 - (int)((MUL16(d < 0 ? -d : d, 13 * 546)) >> 14) + (i == 1 ? 3 : 0);

				lvl_y[j] = MAX(lvl_y[j], l);
			}
		}
	}
	for (int j = 0; j < DEMO_H / 2; j++) {
		int y = 2 * j;
		uint32_t f0 = fade < 16 ? dd_pat[fade][y & 3] : 0;
		uint32_t f1 = fade < 16 ? dd_pat[fade][(y + 1) & 3] : 0;
		uint32_t v0 = dd_pat[lvl_y[j]][y & 3] | f0, v1 = dd_pat[lvl_y[j]][(y + 1) & 3] | f1;
		int a = tb + fsin(y * 3 + (int)(t / 7), 40) + (int)(MUL16(y, twist) >> 8);
		int cx = 256 + fsin(y * 2 + (int)(t / 3), 48);
		int w0 = cx - TW_C, l0 = w0 >> 5, s = (w0 & 31) >> 2;
		int ai = (a & (DEMO_ANG / 4 - 1)) >> 1;
		const uint32_t *m = tw_msk[ai][s];
		const uint32_t *pa = tw_pix[ai][s][y & 3], *pb = tw_pix[ai][s][(y + 1) & 3];
		uint32_t *r0 = p, *r1 = p + DD_LPR;

		/* the bar only where it changed (most rows: only the twister) */
		if (tw_lvl[j] != lvl_y[j] || tw_l0[j] != l0 || fade < 16) {
			for (int l = 0; l < l0; l++) {
				r0[l] = v0;
				r1[l] = v1;
			}
			for (int l = l0 + TW_L; l < DD_LPR; l++) {
				r0[l] = v0;
				r1[l] = v1;
			}
			tw_lvl[j] = (int8_t)(fade < 16 ? -1 : lvl_y[j]);
			tw_l0[j] = (int8_t)l0;
		}
		r0 += l0;
		r1 += l0;
		if (fade >= 16) {
			/* unrolled: TW_L longs */
#define TW1(l)                                                                                     \
	do {                                                                                       \
		r0[l] = (v0 & m[l]) | pa[l];                                                       \
		r1[l] = (v1 & m[l]) | pb[l];                                                       \
	} while (0)
			TW1(0);
			TW1(1);
			TW1(2);
			TW1(3);
			TW1(4);
			TW1(5);
#undef TW1
		} else {
			for (int l = 0; l < TW_L; l++) {
				r0[l] = (v0 & m[l]) | pa[l] | f0;
				r1[l] = (v1 & m[l]) | pb[l] | f1;
			}
		}
		p += 2 * DD_LPR;
	}
}

/* ======================================================== scroller === */

static const char scroll_text[] =
	"HELLO 40C3!   ZEPHYR RTOS RUNS ON A MACINTOSH CLASSIC: 68000 AT 7.83 MHZ, "
	"4 MB RAM, 512 X 342 PIXELS, 1 BIT, NO FPU, NO BLITTER...   "
	"GREETINGS TO THE ZEPHYR PROJECT AND EVERYONE WHO CONTRIBUTES TO IT * "
	"THE 68K AND CLASSIC MAC RETRO COMMUNITY * THE EMULATOR AUTHORS WHO KEEP OLD "
	"MACHINES ALIVE * EVERY HACKERSPACE, CHAOS TREFF AND ERFA * THE DEMOSCENE * "
	"AND YOU, IN THE HALL OR ON THE STREAM.   BE EXCELLENT TO EACH OTHER!      ";

#define SC_ADV   24  /* 6x10 font scaled 4x */
#define SC_H     36  /* font rows 1..8 x 4 + shadow */
#define SC_SW    128 /* strip: 1024-pixel ring */
#define SC_Y0    148 /* top of the strip at the wave's zero line */
#define SC_AMP   64
#define SC_SPEED 190 /* pixels per second */

/* 4 copies, copy s shifted left by 2s pixels */
static uint8_t strip[4][SC_H * SC_SW];
/* the same with the right / left nibble forced black: a screen byte made of
 * two columns is one AND of the two */
static uint8_t strip_h[4][SC_H * SC_SW], strip_l[4][SC_H * SC_SW];
static int16_t sc_y0[DEMO_STRIDE], sc_y1[DEMO_STRIDE];
static int sc_next; /* next glyph to draw into the strip */

/*
 * Glyph i as an opaque 24-pixel cell (glyph 4x scaled, dithered drop shadow
 * 2 pixels down/right, black around it) written into all four copies. The
 * 6x10 glyphs leave their 6th column empty, so the shadow stays inside the
 * cell.
 */
static void scroller_glyph(int i)
{
	const int n = (int)sizeof(scroll_text) - 1;
	int g = demo_glyph(i < n ? scroll_text[i] : ' ');
	uint32_t m[8], cell[SC_H];

	for (int r = 0; r < 8; r++) {
		uint8_t bits = dd_glyph_row(g, r + 1);

		m[r] = 0;
		for (int c = 0; c < 6; c++) {
			if (bits & (0x80u >> c)) {
				m[r] |= 0xF0000000u >> (4 * c);
			}
		}
	}
	for (int y = 0; y < SC_H; y++) {
		uint32_t gm = y < 32 ? m[y >> 2] : 0;
		uint32_t sm = (y >= 2 && y < 34) ? m[(y - 2) >> 2] >> 2 : 0;
		uint32_t v = 0xFFFFFF00u;

		v &= ~(sm & ~dd_pat[5][y & 3]); /* shadow: the white pixels of a dither */
		v &= ~gm;                        /* glyph: white */
		cell[y] = v;
	}
	for (int s = 0; s < 4; s++) {
		int x = DEMO_W + (int)MUL16(i, SC_ADV) - 2 * s;
		int b0 = x >> 3;
		unsigned int sh = (unsigned int)x & 7u;
		uint32_t mk = 0xFFFFFF00u >> sh;
		uint8_t m0 = (uint8_t)(mk >> 24), m1 = (uint8_t)(mk >> 16), m2 = (uint8_t)(mk >> 8),
			m3 = (uint8_t)mk;
		int o[4] = {b0 & (SC_SW - 1), (b0 + 1) & (SC_SW - 1), (b0 + 2) & (SC_SW - 1),
			    (b0 + 3) & (SC_SW - 1)};
		uint8_t mb[4] = {m0, m1, m2, m3};

		for (int y = 0; y < SC_H; y++) {
			uint32_t v = cell[y] >> sh;
			int r = y * SC_SW;

			for (int k = 0; k < 4; k++) {
				uint8_t *pp = &strip[s][r + o[k]];
				uint8_t vb = (uint8_t)(v >> (24 - 8 * k));

				*pp = (uint8_t)((*pp & ~mb[k]) | (vb & mb[k]));
				strip_h[s][r + o[k]] = *pp | 0x0F;
				strip_l[s][r + o[k]] = *pp | 0xF0;
			}
		}
	}
}

/* n screen rows of one byte column: d = a & b (b may be all 0xFF: c_one) */
static inline void sc_rows(uint8_t *d, const uint8_t *a, const uint8_t *b, int n)
{
	for (; n >= 4; n -= 4, a += 4 * SC_SW, b += 4 * SC_SW, d += 4 * DEMO_STRIDE) {
		d[0] = a[0] & b[0];
		d[DEMO_STRIDE] = a[SC_SW] & b[SC_SW];
		d[2 * DEMO_STRIDE] = a[2 * SC_SW] & b[2 * SC_SW];
		d[3 * DEMO_STRIDE] = a[3 * SC_SW] & b[3 * SC_SW];
	}
	for (; n > 0; n--, a += SC_SW, b += SC_SW, d += DEMO_STRIDE) {
		*d = *a & *b;
	}
}

static inline void sc_rows1(uint8_t *d, const uint8_t *a, int n)
{
	for (; n >= 4; n -= 4, a += 4 * SC_SW, d += 4 * DEMO_STRIDE) {
		d[0] = a[0];
		d[DEMO_STRIDE] = a[SC_SW];
		d[2 * DEMO_STRIDE] = a[2 * SC_SW];
		d[3 * DEMO_STRIDE] = a[3 * SC_SW];
	}
	for (; n > 0; n--, a += SC_SW, d += DEMO_STRIDE) {
		*d = *a;
	}
}

static void scroller_enter(void)
{
	uint32_t *s = dd_screen();

	dd_fill(s, 0, DEMO_H, DD_BLACK);
	/* a dither bar above and one below the wave */
	for (int y = 6; y < 44; y++) {
		int lvl = 3 + (y < 25 ? (y - 6) / 3 : (43 - y) / 3);
		int yb = DEMO_H - 1 - y;

		dd_span(s, y, 0, DEMO_W, dd_pat[lvl][y & 3]);
		dd_span(s, yb, 0, DEMO_W, dd_pat[lvl][yb & 3]);
	}
	for (int b = 0; b < DEMO_STRIDE; b++) {
		sc_y0[b] = sc_y1[b] = SC_Y0;
	}
	memset(strip, 0xFF, sizeof(strip));
	memset(strip_h, 0xFF, sizeof(strip_h));
	memset(strip_l, 0xFF, sizeof(strip_l));
	sc_next = 0;
}

static void scroller_frame(uint32_t t, uint32_t len)
{
	uint8_t *scr = (uint8_t *)dd_screen();
	int32_t p = demo_scroll_pos(t, SC_SPEED) + DEMO_W; /* strip pixel at the left edge */
	int16_t yo[2 * DEMO_STRIDE];
	const uint8_t *src, *srcl;
	int q;

	ARG_UNUSED(len);
	p = MAX(p, 0) & ~1;
	/* glyphs that are about to scroll in */
	while (DEMO_W + sc_next * SC_ADV < p + DEMO_W + 2 * SC_ADV) {
		scroller_glyph(sc_next++);
	}
	src = strip_h[(p >> 1) & 3];
	srcl = strip_l[(p >> 1) & 3];
	q = (int)(p >> 3);
	int p1 = (int)((t * 3u) >> 3), p2 = (int)(t >> 2);

	for (int c = 0; c < 2 * DEMO_STRIDE; c++) {
		/* demo_scroll_y() with the table sine */
		yo[c] = (int16_t)(SC_Y0 + ((MUL16(SC_AMP, dd_sin[(c * 7 + p1) & DEMO_ANG_MSK]) +
					    MUL16(SC_AMP, dd_sin[(c * 13 - p2) & DEMO_ANG_MSK])) >>
					   (DEMO_Q + 1)));
	}

	for (int b = 0; b < DEMO_STRIDE; b++) {
		int yh = yo[2 * b], yl = yo[2 * b + 1];
		/* neighbouring columns are a few pixels apart: the two nibble
		 * columns always overlap */
		int n0 = MIN(yh, yl), n1 = MAX(yh, yl) + SC_H;
		const uint8_t *s0 = src + ((q + b) & (SC_SW - 1));
		const uint8_t *s1 = srcl + ((q + b) & (SC_SW - 1));
		uint8_t *d;
		int top = yl - yh; /* > 0: the left nibble column is higher */

		/* rows this column covered last frame and does not now */
		d = scr + (sc_y0[b] << 6) + b;
		for (int y = sc_y0[b]; y < n0; y++, d += DEMO_STRIDE) {
			*d = 0xFF;
		}
		d = scr + (MAX(n1, sc_y0[b]) << 6) + b;
		for (int y = MAX(n1, sc_y0[b]); y < sc_y1[b]; y++, d += DEMO_STRIDE) {
			*d = 0xFF;
		}
		d = scr + (n0 << 6) + b;
		if (top >= 0) {
			/* left nibble column higher: left only, both, right only */
			sc_rows1(d, s0, top);
			sc_rows(d + (top << 6), s0 + top * SC_SW, s1, SC_H - top);
			sc_rows1(d + (SC_H << 6), s1 + (SC_H - top) * SC_SW, top);
		} else {
			int up = -top;

			sc_rows1(d, s1, up);
			sc_rows(d + (up << 6), s1 + up * SC_SW, s0, SC_H - up);
			sc_rows1(d + (SC_H << 6), s0 + (SC_H - up) * SC_SW, up);
		}
		sc_y0[b] = (int16_t)n0;
		sc_y1[b] = (int16_t)n1;
	}
}

/* =========================================================== end === */

static int end_typed;

static void end_enter(void)
{
	back_reset();
	stars_init();
	vec_last_t = 0;
	end_typed = 0;
	for (int i = 0; i < n_logo; i++) {
		logo_block(logo_x(logo[i].gx, 256, 8), logo_y(logo[i].gy, 66, 8), 8, 16, &once);
	}
}

static void end_frame(uint32_t t, uint32_t len)
{
	static const struct {
		const char *s;
		int y, scale;
	} lines[] = {
		{"made with Zephyr RTOS", 116, 2},
		{"on a Macintosh Classic", 140, 2},
		{"code, pixels and words: the Zephyntosh project", 180, 1},
		{"68000 @ 7.83 MHz, 4 MB RAM, 512 x 342, 1 bit, no FPU", 194, 1},
		{"all effects in fixed point and ordered dither", 208, 1},
		{"font: X11 misc-fixed 6x10 (public domain)", 222, 1},
		{"sound: none - this Mac is busy drawing", 236, 1},
		{"greetings to everyone at 40C3 - see you at 41C3!", 264, 1},
		{"Q returns to the shell", 312, 1},
	};
	int dt = (int)MIN(t - vec_last_t, 200u);
	int typed = (int)t / 28, k = 0;
	struct demo_mat rot;

	if (fade_out(t, len, 2500)) {
		return;
	}
	vec_last_t = t;
	stars_erase();
	dd_dirty_fill(dd_back, obj_prev, DD_BLACK);
	for (size_t i = 0; i < ARRAY_SIZE(lines); i++) {
		int n = (int)strlen(lines[i].s), shown = CLAMP(end_typed - k, 0, n);

		type_text(lines[i].s, &shown, typed - k, text_x(lines[i].s, lines[i].scale),
			  lines[i].y, lines[i].scale);
		k += n;
	}
	end_typed = MAX(end_typed, MIN(typed, k));
	/* two small kites turning next to the credits */
	demo_mat_rot(&rot, 40, (int)(t / 3), fsin((int)(t / 5), 40));
	model_draw(1, &rot, 80, 48, 200, 300, false, t);
	model_draw(1, &rot, 80, 464, 200, 300, false, t);
	stars_draw(1 + dt / 8, 256, 171, DEMO_H);
	{
		static int16_t old_off[N_STARS];
		static uint8_t old_rows[N_STARS];

		back_present();
		stars_present(old_off, old_rows);
		memcpy(old_off, star_off, sizeof(old_off));
		memcpy(old_rows, star_rows, sizeof(old_rows));
	}
}

/* ======================================================= dispatch === */

/*
 * Precalculation in slices of a few ms: texture rows, ring rows, twister
 * angles. Returns the progress out of 256.
 */
enum { PC_TEX = 256, PC_RING = RING_CY2 + 1, PC_TW = TW_ANG };
#define PC_S_TEX  1                            /* first texture slice */
#define PC_S_RING (PC_S_TEX + PC_TEX / 8)        /* first ring slice */
#define PC_S_TW   (PC_S_RING + (PC_RING + 1) / 2) /* first twister slice */
#define PC_TOTAL  (PC_S_TW + (PC_TW + 3) / 4)

static int pc_step;

int fx_precalc_step(void)
{
	int s = pc_step;

	if (s >= PC_TOTAL) {
		return 256;
	}
	if (s == 0) {
		demo_tables_init();
		dd_init();
		n_logo = demo_logo_cells(logo, DEMO_LOGO_MAX);
		normals_init();
	} else if (s < PC_S_RING) {
		s -= PC_S_TEX;
		for (int v = s * 8; v < s * 8 + 8; v++) {
			roto_row(v);
		}
	} else if (s < PC_S_TW) {
		s -= PC_S_RING;
		rings_row(2 * s);
		if (2 * s + 1 < PC_RING) {
			rings_row(2 * s + 1);
		}
	} else {
		s -= PC_S_TW;
		for (int a = s * 4; a < s * 4 + 4 && a < TW_ANG; a++) {
			twister_angle(a);
		}
	}
	pc_step++;
	return pc_step * 256 / PC_TOTAL;
}

void fx_enter(int part)
{
	switch (part) {
	case DEMO_P_INTRO: intro_enter(); break;
	case DEMO_P_VECTORS: vectors_enter(); break;
	case DEMO_P_RINGS: break; /* every frame draws the whole screen */
	case DEMO_P_ROTO: roto_enter(); break;
	case DEMO_P_TWISTER: twister_enter(); break;
	case DEMO_P_SCROLLER: scroller_enter(); break;
	case DEMO_P_END: end_enter(); break;
	default: break;
	}
}

void fx_frame(int part, uint32_t t, uint32_t len)
{
	switch (part) {
	case DEMO_P_INTRO: intro_frame(t, len); break;
	case DEMO_P_VECTORS: vectors_frame(t, len); break;
	case DEMO_P_RINGS: rings_frame(t, len); break;
	case DEMO_P_ROTO: roto_frame(t, len); break;
	case DEMO_P_TWISTER: twister_frame(t, len); break;
	case DEMO_P_SCROLLER: scroller_frame(t, len); break;
	case DEMO_P_END: end_frame(t, len); break;
	default: break;
	}
}
