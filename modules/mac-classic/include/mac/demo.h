/*
 * zdemo: a demoscene-style demo for 40C3 on the compact Mac screen. This
 * header is the portable math (subsys/demo/demo_core.c): tables, fixed
 * point 3D, dither patterns, the timeline, scroller layout, effect
 * parameters. No OS calls and no drawing; unit-tested on native_sim and
 * qemu m68000 (tests/demo).
 *
 * Screen bits as on the Mac: 512x342, 64 bytes per row, MSB = leftmost
 * pixel, 1 = black. "Brightness" levels 0..16 count white pixels per 4x4
 * cell of the ordered dither (0 = black, 16 = white).
 *
 * Angles: DEMO_ANG (1024) steps per turn. Sines and rotation matrices are
 * Q14 (16384 = 1.0).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_DEMO_H_
#define MAC_DEMO_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- screen ---- */
#define DEMO_W      512
#define DEMO_H      342
#define DEMO_STRIDE 64 /* bytes per row */

/* ---- tables ---- */
#define DEMO_ANG     1024     /* angle steps per turn */
#define DEMO_ANG_MSK (DEMO_ANG - 1)
#define DEMO_Q       14       /* sin/cos and matrices: Q14 */
#define DEMO_ONE     (1 << DEMO_Q)

/* Quarter wave, 257 entries: 16384 * sin(i * 90 deg / 256). */
extern const int16_t demo_sin_quarter[257];

/* sin and cos of angle a (any int, taken modulo DEMO_ANG), Q14 */
int16_t demo_sin(int a);
int16_t demo_cos(int a);

/* Reciprocal table: demo_recip(z) = 65536 / z for 1 <= z < DEMO_RECIP_N
 * (z <= 0 gives 65535, z >= DEMO_RECIP_N gives the last entry). */
#define DEMO_RECIP_N 2048
void demo_tables_init(void); /* fills the reciprocal table (once) */
uint16_t demo_recip(int z);

/* Integer square root: floor(sqrt(v)). */
uint32_t demo_isqrt(uint32_t v);

/* xorshift32; never returns 0 for a non-zero state */
uint32_t demo_rand(uint32_t *state);

/* ---- fixed-point 3D ---- */
struct demo_mat {
	int16_t m[3][3]; /* Q14, row-major: out[i] = sum_j m[i][j] * v[j] */
};

/* Rotation about X by ax, then Y by ay, then Z by az (R = Rz * Ry * Rx). */
void demo_mat_rot(struct demo_mat *r, int ax, int ay, int az);

/* out = R * v (coordinates in model units; result in the same units) */
void demo_mat_apply(const struct demo_mat *r, const int16_t v[3], int16_t out[3]);

/*
 * Perspective projection of camera-space (x, y, z) with the viewer at
 * z = -dist looking towards +z: sx = cx + x * focal / (z + dist), y down.
 * Returns false (and leaves sx/sy) if z + dist < 16 (behind / too close).
 */
bool demo_project(int x, int y, int z, int dist, int focal, int cx, int cy, int16_t *sx,
		  int16_t *sy);

/* z component of (b - a) x (c - a) on screen. With y down, > 0 means a, b,
 * c run clockwise on the screen: the faces of our models are visible then. */
int32_t demo_cross_z(int ax, int ay, int bx, int by, int cx, int cy);

/* Brightness 0..16 of a face from the z of its unit normal (Q14, pointing
 * away from the viewer is > 0 in our camera space, so -nz faces us),
 * with an ambient floor. */
int demo_shade(int nz_q14, int ambient);

/* ---- ordered dither ---- */
#define DEMO_LEVELS 17 /* brightness 0..16 */
extern const uint8_t demo_bayer4[4][4]; /* thresholds 0..15 */

/* 32 screen pixels (one long, MSB = left) of row `row` at brightness
 * `level` (clamped to 0..16): a pixel is white (0) if bayer < level. */
uint32_t demo_dither_long(int level, int row);

/* ---- easing ---- */
/* Cubic ease-out of t in [0, dur]: 0..4096 (Q12). t < 0 -> 0, t > dur -> 4096. */
int demo_ease_out(int32_t t, int32_t dur);
/* The same without a division per call: inv = demo_ease_inv(dur), which
 * is 0 (use demo_ease_out) unless 1025 <= dur <= 32767. Within 1/4096 of
 * demo_ease_out. */
uint16_t demo_ease_inv(int32_t dur);
int demo_ease_out_inv(int32_t t, int32_t dur, uint16_t inv);
/* Smoothstep (ease in and out), same ranges. */
int demo_smooth(int32_t t, int32_t dur);

/* ---- timeline ---- */
enum demo_part_id {
	DEMO_P_INTRO,    /* "40C3" assembled from flying blocks */
	DEMO_P_VECTORS,  /* dither-shaded filled 3D objects over a starfield */
	DEMO_P_RINGS,    /* XOR interference circles */
	DEMO_P_ROTO,     /* rotozoomer of a 1-bit texture */
	DEMO_P_TWISTER,  /* dither raster bars and a twister */
	DEMO_P_SCROLLER, /* big sine scroller with the greetings */
	DEMO_P_END,      /* credits */
	DEMO_PARTS
};

struct demo_part_def {
	const char *name;
	uint32_t ms; /* duration */
};

extern const struct demo_part_def demo_parts[DEMO_PARTS];

uint32_t demo_part_start(int part); /* ms from the start of the demo */
uint32_t demo_total_ms(void);
/* Part playing at demo time t (ms), local time in *local. DEMO_PARTS once
 * the demo is over (*local = t - total). */
int demo_part_at(uint32_t t, uint32_t *local);

/* Fade at the part edges: brightness cap 0..16 for local time lt of a part
 * of length len (fade in over fin ms, fade out over fout ms). */
int demo_fade_level(uint32_t lt, uint32_t len, uint32_t fin, uint32_t fout);

/* ---- intro logo: "40C3" in our block letters ---- */
#define DEMO_LOGO_COLS  5 /* grid cells per letter */
#define DEMO_LOGO_ROWS  7
#define DEMO_LOGO_CHARS 4
#define DEMO_LOGO_GRID_W (DEMO_LOGO_CHARS * (DEMO_LOGO_COLS + 1) - 1) /* 23 */
#define DEMO_LOGO_MAX   (DEMO_LOGO_CHARS * DEMO_LOGO_COLS * DEMO_LOGO_ROWS)

extern const char *const demo_logo_art[DEMO_LOGO_CHARS][DEMO_LOGO_ROWS];

struct demo_cell {
	int8_t gx, gy; /* grid position in the whole logo (0..22, 0..6) */
};

/* The cells of the logo, letter by letter, rows top down. Returns the count. */
int demo_logo_cells(struct demo_cell *out, int max);

/* ---- starfield ---- */
struct demo_star {
	int16_t x, y; /* -512..511, -512..511 */
	int16_t z;    /* 1..DEMO_STAR_Z */
};
#define DEMO_STAR_Z 1024

void demo_star_reset(struct demo_star *s, uint32_t *seed, bool far);
/* Move towards the viewer by dz; stars that pass the viewer restart far away. */
void demo_stars_step(struct demo_star *s, int n, int dz, uint32_t *seed);

/* ---- interference rings ---- */
/*
 * Concentric rings around (cx, cy), ring_w pixels wide, alternating
 * white/black starting black at the centre: pixel (x, y) is black if
 * (isqrt(dx^2 + dy^2) / ring_w) is even. demo_ring_row() lists the x where
 * the colour changes along row y within [0, w): out[0] is the colour at
 * x = 0 (1 = black), then up to max-1 increasing toggle positions. Returns
 * the number of toggles. At most 96 rings on each side of the centre are
 * listed (1056 pixels at ring_w 11).
 */
int demo_ring_row(int y, int w, int cx, int cy, int ring_w, int16_t *out, int max);
bool demo_ring_black(int x, int y, int cx, int cy, int ring_w);

/* ---- rotozoomer ---- */
struct demo_roto {
	/* texture coordinates, 16.16, for the top-left cell and the steps per
	 * cell to the right (dux, dvx) and per cell row down (duy, dvy) */
	int32_t u0, v0, dux, dvx, duy, dvy;
};
/* Rotozoom parameters at local time t for a w x h cell window. */
void demo_roto_at(uint32_t t, int w, int h, struct demo_roto *r);

/* ---- twister ---- */
/*
 * Twister row y at time t: the four corners of a square bar of half-width
 * r turned by angle a(y, t), seen from the front: x[i] = cx + r * sin(a +
 * i * 90 deg) (with a sqrt(2) factor so the corners touch +-r*1.41). A face
 * i (x[i] .. x[i+1]) is visible if x[i+1] > x[i]; its brightness comes from
 * its width. Returns the angle.
 */
int demo_twist_row(int y, uint32_t t, int cx, int r, int16_t x[4]);
int demo_twist_face_level(int width, int r);

/* ---- sine scroller ---- */
/* Font index (0..95, ASCII 32..127) of character c; '?' for anything else. */
int demo_glyph(char c);
/* Width in pixels of text laid out with advance adv per character. */
int32_t demo_text_width(const char *s, int adv);
/* Character under strip x (0 <= x < width): index into s, x inside the cell. */
int demo_text_char_at(const char *s, int adv, int32_t x, int *cell_x);
/* Vertical offset of scroller column col (4-pixel columns) at time t:
 * amp * (sin(col * k1 + t * w1) + sin(col * k2 - t * w2)) / 2. */
int demo_scroll_y(int col, uint32_t t, int amp);
/* Scroll position (pixels of the strip at the left screen edge) at local
 * time t for speed px/s, starting off the right edge. */
int32_t demo_scroll_pos(uint32_t t, int px_per_s);

#ifdef __cplusplus
}
#endif

#endif /* MAC_DEMO_H_ */
