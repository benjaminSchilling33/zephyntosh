/*
 * zdemo portable math (<mac/demo.h>): sine and reciprocal tables, fixed
 * point rotation and projection, ordered dither, easing, the timeline, the
 * logo grid, starfield, interference ring spans, rotozoom and twister
 * parameters, scroller layout. No OS calls, no floating point.
 *
 * Multiplications are written as 16 x 16 -> 32 bit where the hot paths use
 * them (the 68000 has muls.w/mulu.w only; 32-bit products are library
 * calls).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <mac/demo.h>

/* 16 x 16 -> 32 bit signed product (one muls.w on the 68000) */
#define MUL16(a, b) ((int32_t)(int16_t)(a) * (int16_t)(b))

/* 16384 * sin(i * 90 deg / 256), i = 0..256 */
const int16_t demo_sin_quarter[257] = {
	0, 101, 201, 302, 402, 503, 603, 704, 804, 904, 1005, 1105,
	1205, 1306, 1406, 1506, 1606, 1706, 1806, 1906, 2006, 2105, 2205, 2305,
	2404, 2503, 2603, 2702, 2801, 2900, 2999, 3098, 3196, 3295, 3393, 3492,
	3590, 3688, 3786, 3883, 3981, 4078, 4176, 4273, 4370, 4467, 4563, 4660,
	4756, 4852, 4948, 5044, 5139, 5235, 5330, 5425, 5520, 5614, 5708, 5803,
	5897, 5990, 6084, 6177, 6270, 6363, 6455, 6547, 6639, 6731, 6823, 6914,
	7005, 7096, 7186, 7276, 7366, 7456, 7545, 7635, 7723, 7812, 7900, 7988,
	8076, 8163, 8250, 8337, 8423, 8509, 8595, 8680, 8765, 8850, 8935, 9019,
	9102, 9186, 9269, 9352, 9434, 9516, 9598, 9679, 9760, 9841, 9921, 10001,
	10080, 10159, 10238, 10316, 10394, 10471, 10549, 10625, 10702, 10778, 10853, 10928,
	11003, 11077, 11151, 11224, 11297, 11370, 11442, 11514, 11585, 11656, 11727, 11797,
	11866, 11935, 12004, 12072, 12140, 12207, 12274, 12340, 12406, 12472, 12537, 12601,
	12665, 12729, 12792, 12854, 12916, 12978, 13039, 13100, 13160, 13219, 13279, 13337,
	13395, 13453, 13510, 13567, 13623, 13678, 13733, 13788, 13842, 13896, 13949, 14001,
	14053, 14104, 14155, 14206, 14256, 14305, 14354, 14402, 14449, 14497, 14543, 14589,
	14635, 14680, 14724, 14768, 14811, 14854, 14896, 14937, 14978, 15019, 15059, 15098,
	15137, 15175, 15213, 15250, 15286, 15322, 15357, 15392, 15426, 15460, 15493, 15525,
	15557, 15588, 15619, 15649, 15679, 15707, 15736, 15763, 15791, 15817, 15843, 15868,
	15893, 15917, 15941, 15964, 15986, 16008, 16029, 16049, 16069, 16088, 16107, 16125,
	16143, 16160, 16176, 16192, 16207, 16221, 16235, 16248, 16261, 16273, 16284, 16295,
	16305, 16315, 16324, 16332, 16340, 16347, 16353, 16359, 16364, 16369, 16373, 16376,
	16379, 16381, 16383, 16384, 16384,
};

int16_t demo_sin(int a)
{
	unsigned int i = (unsigned int)a & DEMO_ANG_MSK;

	switch (i >> 8) {
	case 0: return demo_sin_quarter[i];
	case 1: return demo_sin_quarter[512 - i];
	case 2: return (int16_t)-demo_sin_quarter[i - 512];
	default: return (int16_t)-demo_sin_quarter[1024 - i];
	}
}

int16_t demo_cos(int a)
{
	return demo_sin(a + DEMO_ANG / 4);
}

static uint16_t recip_tab[DEMO_RECIP_N];

void demo_tables_init(void)
{
	if (recip_tab[1] != 0) {
		return;
	}
	recip_tab[0] = 65535;
	recip_tab[1] = 65535; /* 65536 does not fit */
	for (uint32_t z = 2; z < DEMO_RECIP_N; z++) {
		recip_tab[z] = (uint16_t)(65536u / z);
	}
}

uint16_t demo_recip(int z)
{
	if (z <= 0) {
		return 65535;
	}
	if (z >= DEMO_RECIP_N) {
		z = DEMO_RECIP_N - 1;
	}
	return recip_tab[z];
}

uint32_t demo_isqrt(uint32_t v)
{
	uint32_t r = 0, bit = 1u << 30;

	while (bit > v) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

uint32_t demo_rand(uint32_t *state)
{
	uint32_t x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

/* ------------------------------------------------------------- 3D --- */

static inline int16_t q14mul(int a, int b)
{
	return (int16_t)(MUL16(a, b) >> DEMO_Q);
}

void demo_mat_rot(struct demo_mat *r, int ax, int ay, int az)
{
	int sx = demo_sin(ax), cx = demo_cos(ax);
	int sy = demo_sin(ay), cy = demo_cos(ay);
	int sz = demo_sin(az), cz = demo_cos(az);
	int sysx = q14mul(sy, sx), sycx = q14mul(sy, cx);

	r->m[0][0] = q14mul(cz, cy);
	r->m[0][1] = (int16_t)(q14mul(cz, sysx) - q14mul(sz, cx));
	r->m[0][2] = (int16_t)(q14mul(cz, sycx) + q14mul(sz, sx));
	r->m[1][0] = q14mul(sz, cy);
	r->m[1][1] = (int16_t)(q14mul(sz, sysx) + q14mul(cz, cx));
	r->m[1][2] = (int16_t)(q14mul(sz, sycx) - q14mul(cz, sx));
	r->m[2][0] = (int16_t)-sy;
	r->m[2][1] = q14mul(cy, sx);
	r->m[2][2] = q14mul(cy, cx);
}

void demo_mat_apply(const struct demo_mat *r, const int16_t v[3], int16_t out[3])
{
	for (int i = 0; i < 3; i++) {
		int32_t s = MUL16(r->m[i][0], v[0]) + MUL16(r->m[i][1], v[1]) +
			    MUL16(r->m[i][2], v[2]);

		out[i] = (int16_t)(s >> DEMO_Q);
	}
}

bool demo_project(int x, int y, int z, int dist, int focal, int cx, int cy, int16_t *sx,
		  int16_t *sy)
{
	int d = z + dist;
	int16_t k;

	if (d < 16) {
		return false;
	}
	/* k = focal * 256 / d (<= 8192 for focal <= 512): 8.8 scale */
	k = (int16_t)(((uint32_t)(uint16_t)focal * demo_recip(d)) >> 8);
	*sx = (int16_t)(cx + (MUL16(x, k) >> 8));
	*sy = (int16_t)(cy + (MUL16(y, k) >> 8));
	return true;
}

int32_t demo_cross_z(int ax, int ay, int bx, int by, int cx, int cy)
{
	return MUL16(bx - ax, cy - ay) - MUL16(by - ay, cx - ax);
}

int demo_shade(int nz_q14, int ambient)
{
	int l = ambient;

	if (nz_q14 < 0) {
		l += (int)(MUL16(-nz_q14, 16 - ambient) >> DEMO_Q);
	}
	return l < 0 ? 0 : (l > 16 ? 16 : l);
}

/* --------------------------------------------------------- dither --- */

const uint8_t demo_bayer4[4][4] = {
	{0, 8, 2, 10},
	{12, 4, 14, 6},
	{3, 11, 1, 9},
	{15, 7, 13, 5},
};

uint32_t demo_dither_long(int level, int row)
{
	const uint8_t *b = demo_bayer4[row & 3];
	uint32_t nib = 0;

	for (int i = 0; i < 4; i++) {
		if (b[i] >= level) {
			nib |= 8u >> i; /* black */
		}
	}
	return nib * 0x11111111u;
}

/* ---------------------------------------------------------- easing --- */

/* t / dur in Q12; durations up to 2^19 ms (t << 12 fits) */
static int32_t q12_of(int32_t t, int32_t dur)
{
	if (t <= 0 || dur <= 0) {
		return dur <= 0 ? 4096 : 0;
	}
	if (t >= dur) {
		return 4096;
	}
	return (int32_t)(((uint32_t)t << 12) / (uint32_t)dur);
}

static int ease_out_q12(int32_t s)
{
	int32_t u = 4096 - s, u2 = MUL16(u, u) >> 12; /* u <= 4096: 16-bit products */

	return (int)(4096 - (MUL16(u2, u) >> 12));
}

int demo_ease_out(int32_t t, int32_t dur)
{
	return ease_out_q12(q12_of(t, dur));
}

uint16_t demo_ease_inv(int32_t dur)
{
	return (dur >= 1025 && dur <= 32767) ? (uint16_t)((1u << 26) / (uint32_t)dur) : 0;
}

int demo_ease_out_inv(int32_t t, int32_t dur, uint16_t inv)
{
	if (inv == 0) {
		return demo_ease_out(t, dur);
	}
	if (t <= 0) {
		return 0;
	}
	if (t >= dur) {
		return 4096;
	}
	/* t < dur <= 32767: one mulu.w instead of a division */
	return ease_out_q12((int32_t)(((uint32_t)(uint16_t)t * inv) >> 14));
}

int demo_smooth(int32_t t, int32_t dur)
{
	int32_t s = q12_of(t, dur);

	return (int)(MUL16(MUL16(s, s) >> 12, 3 * 4096 - 2 * s) >> 12);
}

/* -------------------------------------------------------- timeline --- */

const struct demo_part_def demo_parts[DEMO_PARTS] = {
	[DEMO_P_INTRO] = {"intro", 14000},
	[DEMO_P_VECTORS] = {"vectors", 28000},
	[DEMO_P_RINGS] = {"rings", 16000},
	[DEMO_P_ROTO] = {"rotozoom", 18000},
	[DEMO_P_TWISTER] = {"twister", 18000},
	[DEMO_P_SCROLLER] = {"scroller", 46000},
	[DEMO_P_END] = {"credits", 20000},
};

uint32_t demo_part_start(int part)
{
	uint32_t t = 0;

	for (int i = 0; i < part && i < DEMO_PARTS; i++) {
		t += demo_parts[i].ms;
	}
	return t;
}

uint32_t demo_total_ms(void)
{
	return demo_part_start(DEMO_PARTS);
}

int demo_part_at(uint32_t t, uint32_t *local)
{
	for (int i = 0; i < DEMO_PARTS; i++) {
		if (t < demo_parts[i].ms) {
			*local = t;
			return i;
		}
		t -= demo_parts[i].ms;
	}
	*local = t;
	return DEMO_PARTS;
}

int demo_fade_level(uint32_t lt, uint32_t len, uint32_t fin, uint32_t fout)
{
	if (lt >= len) {
		return 0;
	}
	if (fin > 0 && lt < fin) {
		return (int)(lt * 16u / fin);
	}
	if (fout > 0 && len - lt < fout) {
		return (int)((len - lt) * 16u / fout);
	}
	return 16;
}

/* ------------------------------------------------------------ logo --- */

/* "40C3" in our own 5x7 block letters */
const char *const demo_logo_art[DEMO_LOGO_CHARS][DEMO_LOGO_ROWS] = {
	{"#..#.", "#..#.", "#..#.", "#####", "...#.", "...#.", "...#."},
	{".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."},
	{".####", "#....", "#....", "#....", "#....", "#....", ".####"},
	{"####.", "....#", "....#", ".###.", "....#", "....#", "####."},
};

int demo_logo_cells(struct demo_cell *out, int max)
{
	int n = 0;

	for (int l = 0; l < DEMO_LOGO_CHARS; l++) {
		for (int y = 0; y < DEMO_LOGO_ROWS; y++) {
			for (int x = 0; x < DEMO_LOGO_COLS; x++) {
				if (demo_logo_art[l][y][x] != '#') {
					continue;
				}
				if (n < max) {
					out[n].gx = (int8_t)(l * (DEMO_LOGO_COLS + 1) + x);
					out[n].gy = (int8_t)y;
				}
				n++;
			}
		}
	}
	return n < max ? n : max;
}

/* ------------------------------------------------------- starfield --- */

void demo_star_reset(struct demo_star *s, uint32_t *seed, bool far)
{
	uint32_t r = demo_rand(seed);

	s->x = (int16_t)((int)(r & 1023) - 512);
	s->y = (int16_t)((int)((r >> 10) & 1023) - 512);
	s->z = (int16_t)(far ? DEMO_STAR_Z - (int)((r >> 20) & 63) : 16 + (int)((r >> 20) % (DEMO_STAR_Z - 16)));
}

void demo_stars_step(struct demo_star *s, int n, int dz, uint32_t *seed)
{
	for (int i = 0; i < n; i++) {
		s[i].z = (int16_t)(s[i].z - dz);
		if (s[i].z < 16) {
			demo_star_reset(&s[i], seed, true);
		}
	}
}

/* ----------------------------------------------------------- rings --- */

bool demo_ring_black(int x, int y, int cx, int cy, int ring_w)
{
	int32_t dx = x - cx, dy = y - cy;

	return ((demo_isqrt((uint32_t)(dx * dx + dy * dy)) / (uint32_t)ring_w) & 1u) == 0;
}

/*
 * Ring k (k >= 1) starts where dx^2 + dy^2 >= (k * ring_w)^2. One scan of
 * dx = 0, 1, 2 ... with d^2 updated by additions finds m_k, the smallest
 * |dx| inside ring k, for all rings that cross the row (no square roots in
 * the loop). Left of the centre the colour changes at x = cx - m_k + 1,
 * right of it at x = cx + m_k.
 */
#define RING_MAX_M 96 /* rings per side; ring_w 11 covers 1056 pixels */

int demo_ring_row(int y, int w, int cx, int cy, int ring_w, int16_t *out, int max)
{
	int32_t dy = y - cy, dy2 = dy * dy;
	int32_t far = (cx > w - cx ? cx : w - cx) + 1;
	int32_t k = (dy < 0 ? -dy : dy) / ring_w + 1;
	int32_t thr = (k * ring_w) * (k * ring_w), d2 = dy2;
	int16_t m[RING_MAX_M];
	int nm = 0, n = 1;

	out[0] = demo_ring_black(0, y, cx, cy, ring_w) ? 1 : 0;
	for (int32_t dx = 0; dx <= far; dx++) {
		while (d2 >= thr && nm < RING_MAX_M) {
			m[nm++] = (int16_t)dx;
			k++;
			thr = (k * ring_w) * (k * ring_w);
		}
		d2 += 2 * dx + 1;
	}
	for (int i = nm - 1; i >= 0; i--) {
		int x = cx - m[i] + 1;

		if (x > 0 && x < w && n < max) {
			out[n++] = (int16_t)x;
		}
	}
	for (int i = 0; i < nm; i++) {
		int x = cx + m[i];

		if (x > 0 && x < w && n < max) {
			out[n++] = (int16_t)x;
		}
	}
	return n - 1;
}

/* ------------------------------------------------------- rotozoom --- */

void demo_roto_at(uint32_t t, int w, int h, struct demo_roto *r)
{
	int a = (int)((t * 3u) / 40u);                 /* ~ 1/14 turn per second */
	int s = demo_sin(a), c = demo_cos(a);
	/* zoom: texels per cell, 16.16: 0.5 .. 2.3 */
	int32_t zoom = 92000 + ((int32_t)demo_sin((int)(t / 9u)) * 58000 / DEMO_ONE);
	int32_t z4 = zoom >> 2;
	/* centre wanders over the texture */
	int32_t cu = (128 << 16) + (int32_t)demo_sin((int)(t / 13u)) * 96 * 4 + (int32_t)t * 400;
	int32_t cv = (128 << 16) + (int32_t)demo_cos((int)(t / 17u)) * 96 * 4 + (int32_t)t * 250;

	r->dux = (z4 * c) >> 12;
	r->dvx = (z4 * s) >> 12;
	r->duy = -r->dvx;
	r->dvy = r->dux;
	r->u0 = cu - (w / 2) * r->dux - (h / 2) * r->duy;
	r->v0 = cv - (w / 2) * r->dvx - (h / 2) * r->dvy;
}

/* -------------------------------------------------------- twister --- */

int demo_twist_row(int y, uint32_t t, int cx, int r, int16_t x[4])
{
	int a = (int)(t / 5u) + ((demo_sin(y * 2 + (int)(t / 7u)) * 3) >> 6) +
		((demo_sin((int)(t / 11u)) >> 4) * y >> 8);
	int rs = (r * 23170) >> DEMO_Q; /* r * sqrt(2) */

	for (int i = 0; i < 4; i++) {
		x[i] = (int16_t)(cx + (((int32_t)(int16_t)rs * demo_sin(a + i * (DEMO_ANG / 4))) >> DEMO_Q));
	}
	return a;
}

int demo_twist_face_level(int width, int r)
{
	int rs2 = 2 * ((r * 23170) >> DEMO_Q);
	int l = rs2 > 0 ? 2 + (width * 14) / rs2 : 0;

	return l > 16 ? 16 : (l < 0 ? 0 : l);
}

/* ------------------------------------------------------- scroller --- */

int demo_glyph(char c)
{
	unsigned char u = (unsigned char)c;

	return (u >= 32 && u < 128) ? u - 32 : '?' - 32;
}

int32_t demo_text_width(const char *s, int adv)
{
	int32_t n = 0;

	while (s[n] != '\0') {
		n++;
	}
	return n * adv;
}

int demo_text_char_at(const char *s, int adv, int32_t x, int *cell_x)
{
	*cell_x = (int)(x % adv);
	return (int)(x / adv);
}

int demo_scroll_y(int col, uint32_t t, int amp)
{
	int p1 = col * 7 + (int)((t * 3u) >> 3);
	int p2 = col * 13 - (int)(t >> 2);

	return (int)((MUL16(amp, demo_sin(p1)) + MUL16(amp, demo_sin(p2))) >> (DEMO_Q + 1));
}

int32_t demo_scroll_pos(uint32_t t, int px_per_s)
{
	return (int32_t)(((uint64_t)t * (uint32_t)px_per_s) / 1000u) - DEMO_W;
}
