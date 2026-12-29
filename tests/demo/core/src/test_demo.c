/*
 * Unit tests of the zdemo math (<mac/demo.h>): sine and reciprocal tables,
 * integer square root, fixed-point rotation, projection, backface culling,
 * shading, ordered dither, easing, the timeline and fades, the logo grid,
 * the starfield, interference ring spans (against a brute force), rotozoom
 * and twister parameters, and the scroller layout.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <mac/demo.h>

static void before(void *f)
{
	ARG_UNUSED(f);
	demo_tables_init();
}

ZTEST_SUITE(demo, NULL, NULL, before, NULL, NULL);

/* ------------------------------------------------------------ tables --- */

ZTEST(demo, test_sin_points)
{
	zassert_equal(demo_sin(0), 0);
	zassert_equal(demo_sin(256), 16384);
	zassert_equal(demo_sin(512), 0);
	zassert_equal(demo_sin(768), -16384);
	zassert_equal(demo_sin(1024), 0);
	zassert_equal(demo_cos(0), 16384);
	zassert_equal(demo_cos(512), -16384);
	/* 30 degrees = 1024/12 steps is not whole; 45 degrees: 11585 = 16384 / sqrt 2 */
	zassert_equal(demo_sin(128), 11585);
	zassert_equal(demo_sin(-256), -16384, "negative angles wrap");
	zassert_equal(demo_sin(256 + 5 * 1024), 16384, "large angles wrap");
}

ZTEST(demo, test_sin_symmetry_and_pythagoras)
{
	for (int a = 0; a < DEMO_ANG; a++) {
		int32_t s = demo_sin(a), c = demo_cos(a);
		int32_t one = (s * s + c * c) >> 14; /* Q14 */

		zassert_equal(demo_sin(a), -demo_sin(-a), "odd at %d", a);
		zassert_equal(demo_sin(a), demo_sin(512 - a), "mirror at %d", a);
		zassert_true(abs((int)one - 16384) <= 4, "sin^2 + cos^2 = %d at %d", one, a);
	}
	for (int a = 0; a < 256; a++) {
		zassert_true(demo_sin(a + 1) >= demo_sin(a), "rising in the first quarter");
	}
}

ZTEST(demo, test_recip)
{
	zassert_equal(demo_recip(1), 65535);
	zassert_equal(demo_recip(2), 32768);
	zassert_equal(demo_recip(300), 65536 / 300);
	zassert_equal(demo_recip(0), 65535, "z <= 0 clamps");
	zassert_equal(demo_recip(-5), 65535);
	zassert_equal(demo_recip(100000), 65536 / (DEMO_RECIP_N - 1), "large z clamps");
	for (int z = 2; z < DEMO_RECIP_N; z++) {
		zassert_equal(demo_recip(z), 65536 / z);
	}
}

ZTEST(demo, test_isqrt)
{
	static const uint32_t v[] = {0, 1, 2, 3, 4, 15, 16, 17, 99, 100, 65535, 65536,
				     1000000, 0x7FFFFFFFu, 0xFFFFFFFFu};

	for (size_t i = 0; i < ARRAY_SIZE(v); i++) {
		uint64_t r = demo_isqrt(v[i]);

		zassert_true(r * r <= v[i] && (r + 1) * (r + 1) > v[i], "isqrt(%u) = %u", v[i],
			     (uint32_t)r);
	}
	for (uint32_t x = 0; x < 5000; x++) {
		uint32_t r = demo_isqrt(x);

		zassert_true(r * r <= x && (r + 1) * (r + 1) > x);
	}
}

ZTEST(demo, test_rand)
{
	uint32_t s = 1, a = demo_rand(&s), b = demo_rand(&s);

	zassert_not_equal(a, 0);
	zassert_not_equal(a, b);
	s = 1;
	zassert_equal(demo_rand(&s), a, "deterministic");
}

/* ---------------------------------------------------------------- 3D --- */

ZTEST(demo, test_rotation_identity_and_axes)
{
	struct demo_mat r;
	int16_t v[3] = {100, -50, 25}, o[3];

	demo_mat_rot(&r, 0, 0, 0);
	demo_mat_apply(&r, v, o);
	zassert_true(abs(o[0] - 100) <= 1 && abs(o[1] + 50) <= 1 && abs(o[2] - 25) <= 1);

	/* 90 degrees about Z: x -> y */
	int16_t x[3] = {100, 0, 0};

	demo_mat_rot(&r, 0, 0, 256);
	demo_mat_apply(&r, x, o);
	zassert_true(abs(o[0]) <= 1 && abs(o[1] - 100) <= 1 && abs(o[2]) <= 1, "%d %d %d", o[0],
		     o[1], o[2]);
	/* 90 degrees about Y: z -> x */
	int16_t z[3] = {0, 0, 100};

	demo_mat_rot(&r, 0, 256, 0);
	demo_mat_apply(&r, z, o);
	zassert_true(abs(o[0] - 100) <= 1 && abs(o[1]) <= 1 && abs(o[2]) <= 1);
	/* 90 degrees about X: y -> z */
	int16_t y[3] = {0, 100, 0};

	demo_mat_rot(&r, 256, 0, 0);
	demo_mat_apply(&r, y, o);
	zassert_true(abs(o[0]) <= 1 && abs(o[1]) <= 1 && abs(o[2] - 100) <= 1);
}

ZTEST(demo, test_rotation_keeps_length)
{
	struct demo_mat r;
	int16_t v[3] = {60, -60, 60}, o[3];
	int32_t l0 = 3 * 60 * 60;

	for (int a = 0; a < DEMO_ANG; a += 37) {
		demo_mat_rot(&r, a, a * 3, a * 7);
		demo_mat_apply(&r, v, o);
		int32_t l = o[0] * o[0] + o[1] * o[1] + o[2] * o[2];

		/* |v| = 103.9: within 1.5% */
		zassert_true(abs((int)(l - l0)) * 100 <= 3 * l0, "|R v|^2 = %d at %d", l, a);
	}
	/* rows of a rotation are unit vectors */
	demo_mat_rot(&r, 100, 200, 300);
	for (int i = 0; i < 3; i++) {
		int32_t n = 0;

		for (int j = 0; j < 3; j++) {
			n += (int32_t)r.m[i][j] * r.m[i][j] >> 14;
		}
		zassert_true(abs((int)n - 16384) < 64, "row %d norm %d", i, n);
	}
}

ZTEST(demo, test_project)
{
	int16_t sx, sy;

	zassert_true(demo_project(0, 0, 0, 300, 300, 256, 171, &sx, &sy));
	zassert_equal(sx, 256);
	zassert_equal(sy, 171);
	/* at z + dist == focal the scale is 1 */
	zassert_true(demo_project(100, -50, 0, 300, 300, 256, 171, &sx, &sy));
	zassert_true(abs(sx - 356) <= 1 && abs(sy - 121) <= 1, "%d,%d", sx, sy);
	/* twice as far: half the offset */
	zassert_true(demo_project(100, 0, 300, 300, 300, 256, 171, &sx, &sy));
	zassert_true(abs(sx - 306) <= 1, "%d", sx);
	/* behind the viewer */
	zassert_false(demo_project(0, 0, -295, 300, 300, 256, 171, &sx, &sy));
}

/* the cube from demo_fx.c: faces clockwise on the screen seen from outside */
static const int16_t cube_v[8][3] = {
	{-50, -50, -50}, {50, -50, -50}, {50, 50, -50}, {-50, 50, -50},
	{-50, -50, 50},  {50, -50, 50},  {50, 50, 50},  {-50, 50, 50},
};
static const uint8_t cube_f[6][4] = {
	{0, 1, 2, 3}, {5, 4, 7, 6}, {4, 5, 1, 0}, {3, 2, 6, 7}, {1, 5, 6, 2}, {4, 0, 3, 7},
};

static int visible_faces(int ax, int ay, int az, bool *front)
{
	struct demo_mat r;
	int16_t s[8][2], o[3];
	int n = 0;

	demo_mat_rot(&r, ax, ay, az);
	for (int i = 0; i < 8; i++) {
		demo_mat_apply(&r, cube_v[i], o);
		zassert_true(demo_project(o[0], o[1], o[2], 320, 300, 256, 171, &s[i][0], &s[i][1]));
	}
	for (int f = 0; f < 6; f++) {
		const uint8_t *q = cube_f[f];
		bool v = demo_cross_z(s[q[0]][0], s[q[0]][1], s[q[1]][0], s[q[1]][1], s[q[2]][0],
				      s[q[2]][1]) > 0;

		if (f == 0 && front) {
			*front = v;
		}
		n += v;
	}
	return n;
}

ZTEST(demo, test_backface_culling)
{
	bool front;

	/* straight on: only the front face (z = -50, towards the viewer) */
	zassert_equal(visible_faces(0, 0, 0, &front), 1);
	zassert_true(front);
	/* turned half way round: the back face instead */
	zassert_equal(visible_faces(0, 512, 0, &front), 1);
	zassert_false(front);
	/* a convex body shows 1 to 3 faces from any side */
	for (int a = 0; a < DEMO_ANG; a += 29) {
		int n = visible_faces(a, a * 2 + 50, a * 5, NULL);

		zassert_true(n >= 1 && n <= 3, "%d faces at %d", n, a);
	}
}

ZTEST(demo, test_shade)
{
	zassert_equal(demo_shade(-16384, 2), 16, "facing the light");
	zassert_equal(demo_shade(16384, 2), 2, "away: ambient");
	zassert_equal(demo_shade(0, 2), 2);
	zassert_equal(demo_shade(-8192, 0), 8);
	zassert_equal(demo_shade(-16384, 20), 16, "clamped");
}

ZTEST(demo, test_dither)
{
	for (int l = 0; l <= 16; l++) {
		int white = 0;

		for (int r = 0; r < 4; r++) {
			uint32_t v = demo_dither_long(l, r);

			zassert_equal(v, (v & 0xF) * 0x11111111u, "repeats every 4 pixels");
			white += 4 - __builtin_popcount(v & 0xF);
		}
		zassert_equal(white, l, "level %d has %d white pixels per 4x4", l, white);
		if (l > 0) {
			for (int r = 0; r < 4; r++) {
				/* ordered: a lighter level only adds white pixels */
				zassert_equal(demo_dither_long(l, r) & ~demo_dither_long(l - 1, r), 0);
			}
		}
	}
	zassert_equal(demo_dither_long(0, 0), 0xFFFFFFFFu, "0 = black");
	zassert_equal(demo_dither_long(16, 3), 0, "16 = white");
	zassert_equal(demo_dither_long(-3, 0), 0xFFFFFFFFu);
	zassert_equal(demo_dither_long(99, 0), 0);
}

ZTEST(demo, test_ease)
{
	zassert_equal(demo_ease_out(0, 1000), 0);
	zassert_equal(demo_ease_out(-5, 1000), 0);
	zassert_equal(demo_ease_out(1000, 1000), 4096);
	zassert_equal(demo_ease_out(5000, 1000), 4096);
	zassert_equal(demo_ease_out(500, 1000), 4096 - 512, "1 - 0.5^3");
	zassert_equal(demo_smooth(500, 1000), 2048);
	zassert_equal(demo_smooth(0, 1000), 0);
	zassert_equal(demo_smooth(1000, 1000), 4096);
	for (int t = 0; t < 1000; t += 10) {
		zassert_true(demo_ease_out(t + 10, 1000) >= demo_ease_out(t, 1000));
		zassert_true(demo_smooth(t + 10, 1000) >= demo_smooth(t, 1000));
	}
	/* the division-free variant */
	uint16_t inv = demo_ease_inv(1800);

	zassert_not_equal(inv, 0);
	zassert_equal(demo_ease_inv(600), 0, "too short: no table");
	for (int t = -100; t < 2000; t += 7) {
		int a = demo_ease_out(t, 1800), b = demo_ease_out_inv(t, 1800, inv);

		zassert_true(abs(a - b) <= 8, "t %d: %d vs %d", t, a, b);
	}
	zassert_equal(demo_ease_out_inv(300, 600, 0), demo_ease_out(300, 600));
}

/* ---------------------------------------------------------- timeline --- */

ZTEST(demo, test_timeline)
{
	uint32_t lt, total = demo_total_ms();

	zassert_true(total >= 120000 && total <= 180000, "2-3 minutes: %u ms", total);
	zassert_equal(demo_part_start(0), 0);
	zassert_equal(demo_part_at(0, &lt), DEMO_P_INTRO);
	zassert_equal(lt, 0);
	for (int p = 0; p < DEMO_PARTS; p++) {
		uint32_t s = demo_part_start(p);

		zassert_true(demo_parts[p].ms >= 10000, "part %d long enough", p);
		zassert_not_null(demo_parts[p].name);
		zassert_equal(demo_part_at(s, &lt), p);
		zassert_equal(lt, 0);
		zassert_equal(demo_part_at(s + demo_parts[p].ms - 1, &lt), p);
		zassert_equal(lt, demo_parts[p].ms - 1);
	}
	zassert_equal(demo_part_at(total, &lt), DEMO_PARTS);
	zassert_equal(lt, 0);
	zassert_equal(demo_part_start(DEMO_PARTS), total);
}

ZTEST(demo, test_fade_level)
{
	zassert_equal(demo_fade_level(0, 10000, 500, 800), 0);
	zassert_equal(demo_fade_level(250, 10000, 500, 800), 8);
	zassert_equal(demo_fade_level(500, 10000, 500, 800), 16);
	zassert_equal(demo_fade_level(5000, 10000, 500, 800), 16);
	zassert_equal(demo_fade_level(9600, 10000, 500, 800), 8);
	zassert_equal(demo_fade_level(10000, 10000, 500, 800), 0);
	zassert_equal(demo_fade_level(0, 10000, 0, 0), 16, "no fades");
}

/* ------------------------------------------------------------- logo --- */

ZTEST(demo, test_logo_cells)
{
	struct demo_cell c[DEMO_LOGO_MAX];
	int n = demo_logo_cells(c, DEMO_LOGO_MAX);
	bool seen[DEMO_LOGO_ROWS][DEMO_LOGO_GRID_W] = {0};

	zassert_equal(n, 14 + 19 + 13 + 15, "4, 0, C, 3: %d cells", n);
	for (int i = 0; i < n; i++) {
		zassert_true(c[i].gx >= 0 && c[i].gx < DEMO_LOGO_GRID_W);
		zassert_true(c[i].gy >= 0 && c[i].gy < DEMO_LOGO_ROWS);
		zassert_false(seen[c[i].gy][c[i].gx], "no duplicates");
		seen[c[i].gy][c[i].gx] = true;
		zassert_not_equal(c[i].gx % (DEMO_LOGO_COLS + 1), DEMO_LOGO_COLS,
				  "gap column between letters stays empty");
	}
	/* every letter touches its first and last row */
	for (int l = 0; l < DEMO_LOGO_CHARS; l++) {
		zassert_not_null(strchr(demo_logo_art[l][0], '#'));
		zassert_not_null(strchr(demo_logo_art[l][DEMO_LOGO_ROWS - 1], '#'));
	}
	zassert_equal(demo_logo_cells(c, 10), 10, "truncated to max");
}

/* --------------------------------------------------------- starfield --- */

ZTEST(demo, test_stars)
{
	struct demo_star s[64];
	uint32_t seed = 7;

	for (int i = 0; i < 64; i++) {
		demo_star_reset(&s[i], &seed, false);
		zassert_true(s[i].z >= 16 && s[i].z <= DEMO_STAR_Z);
		zassert_true(s[i].x >= -512 && s[i].x < 512 && s[i].y >= -512 && s[i].y < 512);
	}
	for (int k = 0; k < 500; k++) {
		demo_stars_step(s, 64, 9, &seed);
		for (int i = 0; i < 64; i++) {
			zassert_true(s[i].z >= 16 && s[i].z <= DEMO_STAR_Z, "z %d", s[i].z);
		}
	}
	demo_star_reset(&s[0], &seed, true);
	zassert_true(s[0].z > DEMO_STAR_Z - 64, "restart far away");
}

/* ------------------------------------------------------------- rings --- */

ZTEST(demo, test_ring_rows_match_brute_force)
{
	int16_t tog[200];
	static const int rows[] = {0, 1, 57, 119, 120, 121, 200, 239, 240, 241, 333, 481};
	static const int cxs[] = {384, 380, 372, 100};

	for (size_t ci = 0; ci < ARRAY_SIZE(cxs); ci++) {
		for (size_t ri = 0; ri < ARRAY_SIZE(rows); ri++) {
			int y = rows[ri], cx = cxs[ci];
			int n = demo_ring_row(y, 800, cx, 240, 11, tog, ARRAY_SIZE(tog));
			int c = tog[0], k = 1;

			zassert_true(n < (int)ARRAY_SIZE(tog) - 1, "fits");
			for (int x = 0; x < 800; x++) {
				while (k <= n && tog[k] == x) {
					c ^= 1;
					k++;
				}
				zassert_equal(c, demo_ring_black(x, y, cx, 240, 11) ? 1 : 0,
					      "row %d cx %d x %d", y, cx, x);
			}
			for (int i = 2; i <= n; i++) {
				zassert_true(tog[i] >= tog[i - 1], "toggles in order");
			}
		}
	}
	zassert_true(demo_ring_black(240, 240, 240, 240, 11), "black at the centre");
}

/* ------------------------------------------------------- rotozoom --- */

ZTEST(demo, test_roto)
{
	struct demo_roto r;

	for (uint32_t t = 0; t < 20000; t += 333) {
		demo_roto_at(t, 80, 56, &r);
		/* a rotation times a zoom: the row and column steps are perpendicular
		 * and equally long */
		zassert_equal(r.duy, -r.dvx);
		zassert_equal(r.dvy, r.dux);
		int64_t z2 = (int64_t)r.dux * r.dux + (int64_t)r.dvx * r.dvx;

		/* zoom between 0.5 and 2.3 texels per cell */
		zassert_true(z2 >= (int64_t)32768 * 32768 && z2 <= (int64_t)151000 * 151000,
			     "t %u", t);
		/* the window centre maps to the texture point the start was derived from */
		int64_t cu = r.u0 + 40LL * r.dux + 28LL * r.duy;
		int64_t cv = r.v0 + 40LL * r.dvx + 28LL * r.dvy;

		zassert_true(cu > 0 && cv > 0);
	}
}

/* --------------------------------------------------------- twister --- */

ZTEST(demo, test_twister)
{
	int16_t x[4];

	for (int y = 0; y < 342; y += 7) {
		int vis = 0, width = 0;

		demo_twist_row(y, 1234, 256, 44, x);
		for (int i = 0; i < 4; i++) {
			int a = x[i], b = x[(i + 1) & 3];

			zassert_true(abs(a - 256) <= 63, "corner within r * sqrt 2");
			if (b > a) {
				vis++;
				width += b - a;
			}
		}
		zassert_true(vis >= 1 && vis <= 2, "one or two faces visible");
		/* visible faces span from the leftmost to the rightmost corner */
		int lo = MIN(MIN(x[0], x[1]), MIN(x[2], x[3]));
		int hi = MAX(MAX(x[0], x[1]), MAX(x[2], x[3]));

		zassert_equal(width, hi - lo);
	}
	zassert_equal(demo_twist_face_level(0, 44), 2);
	zassert_equal(demo_twist_face_level(124, 44), 16, "facing: bright");
	zassert_true(demo_twist_face_level(40, 44) < demo_twist_face_level(80, 44));
}

/* -------------------------------------------------------- scroller --- */

ZTEST(demo, test_scroller_layout)
{
	static const char s[] = "HELLO 40C3!";
	int cx;

	zassert_equal(demo_glyph(' '), 0);
	zassert_equal(demo_glyph('A'), 'A' - 32);
	zassert_equal(demo_glyph('\n'), '?' - 32);
	zassert_equal(demo_glyph((char)200), '?' - 32);
	zassert_equal(demo_text_width(s, 24), 11 * 24);
	zassert_equal(demo_text_char_at(s, 24, 0, &cx), 0);
	zassert_equal(cx, 0);
	zassert_equal(demo_text_char_at(s, 24, 24 * 6 + 5, &cx), 6);
	zassert_equal(cx, 5);
	zassert_equal(s[demo_text_char_at(s, 24, 24 * 7 + 23, &cx)], '0');

	/* the strip enters from the right edge and moves at the given speed */
	zassert_equal(demo_scroll_pos(0, 190), -DEMO_W);
	zassert_equal(demo_scroll_pos(1000, 190), 190 - DEMO_W);
	zassert_equal(demo_scroll_pos(46000, 190), 46 * 190 - DEMO_W);

	/* wave: within the amplitude, neighbouring 4-pixel columns close
	 * together (the renderer relies on overlapping nibble columns) */
	for (uint32_t t = 0; t < 46000; t += 777) {
		for (int c = 0; c < 128; c++) {
			int y = demo_scroll_y(c, t, 64), y1 = demo_scroll_y(c + 1, t, 64);

			zassert_true(abs(y) <= 64);
			zassert_true(abs(y1 - y) < 36, "columns overlap: %d vs %d", y, y1);
		}
	}
	zassert_equal(demo_scroll_y(0, 0, 64), 0);
}
