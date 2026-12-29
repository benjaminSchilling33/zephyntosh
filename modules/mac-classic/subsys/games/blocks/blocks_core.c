/*
 * zblocks game logic: bag randomiser, movement with key repeat, rotation
 * with wall kicks, gravity and lock delay, row clears, scoring, levels and
 * the demo autopilot. Portable C, no OS calls (<mac/blocks.h>).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <string.h>
#include <mac/blocks.h>

/* Our own table: 1, 2, 3, 4 rows at once, times the level. */
const uint16_t blk_clear_points[5] = {0, 30, 80, 150, 300};

/* Frames per row (30 fps): 0.9 s per row at level 1, one row a frame at 15. */
const uint8_t blk_gravity[BLK_MAX_LEVEL] = {27, 23, 19, 16, 13, 11, 9, 7, 6, 5, 4, 3, 3, 2, 1};

/* 4x4 masks, rotation 0..3 clockwise (bit 15 = row 0 col 0) */
const uint16_t blk_shapes[BLK_KINDS][4] = {
	{0x0F00, 0x2222, 0x00F0, 0x4444}, /* I */
	{0x6600, 0x6600, 0x6600, 0x6600}, /* O */
	{0x4E00, 0x4640, 0x0E40, 0x4C40}, /* T */
	{0x6C00, 0x4620, 0x06C0, 0x8C40}, /* S */
	{0xC600, 0x2640, 0x0C60, 0x4C80}, /* Z */
	{0x8E00, 0x6440, 0x0E20, 0x44C0}, /* J */
	{0x2E00, 0x4460, 0x0E80, 0xC440}, /* L */
};

/* Rotation kicks, tried in order: in place, sideways by 1, up by 1, sideways by 2 */
static const int8_t kicks[][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {-2, 0}, {2, 0}};

#define SPAWN_X 3

int blk_cells(uint16_t mask, int8_t r[4], int8_t c[4])
{
	int n = 0;

	for (int i = 0; i < 16 && n < 4; i++) {
		if (mask & (0x8000u >> i)) {
			r[n] = (int8_t)(i >> 2);
			c[n] = (int8_t)(i & 3);
			n++;
		}
	}
	return n;
}

uint8_t blk_level_for(uint16_t lines)
{
	unsigned int l = 1u + lines / BLK_LINES_PER_LEVEL;

	return (uint8_t)(l > BLK_MAX_LEVEL ? BLK_MAX_LEVEL : l);
}

bool blk_fits(const struct blk_game *g, uint8_t kind, uint8_t rot, int x, int y)
{
	uint16_t m = blk_shapes[kind - 1][rot & 3];

	for (int r = 0; r < 4; r++, m <<= 4) {
		unsigned int n = (m >> 12) & 0xFu;
		int row = y + r;

		if (n == 0) {
			continue;
		}
		if (row >= BLK_H) {
			return false;
		}
		for (int c = 0; c < 4; c++) {
			int col = x + c;

			if (!(n & (8u >> c))) {
				continue;
			}
			if (col < 0 || col >= BLK_W) {
				return false;
			}
			if (row >= 0 && g->board[row][col] != BLK_EMPTY) {
				return false;
			}
		}
	}
	return true;
}

int blk_ghost_y(const struct blk_game *g)
{
	int y = g->py;

	if (g->cur == 0) {
		return y;
	}
	while (blk_fits(g, g->cur, g->rot, g->px, y + 1)) {
		y++;
	}
	return y;
}

uint8_t blk_bag_draw(struct blk_game *g)
{
	if (g->bag_n == 0) {
		for (int i = 0; i < BLK_KINDS; i++) {
			g->bag[i] = (uint8_t)(i + 1);
		}
		/* Fisher-Yates */
		for (int i = BLK_KINDS - 1; i > 0; i--) {
			int j = (int)(g->rand() % (uint32_t)(i + 1));
			uint8_t t = g->bag[i];

			g->bag[i] = g->bag[j];
			g->bag[j] = t;
		}
		g->bag_n = BLK_KINDS;
	}
	return g->bag[--g->bag_n];
}

static int top_row(uint16_t mask)
{
	int r = 0;

	while (r < 3 && !(mask & (0xF000u >> (4 * r)))) {
		r++;
	}
	return r;
}

/* Put kind at the spawn place; game over if it does not fit. */
static uint8_t place_new(struct blk_game *g, uint8_t kind)
{
	g->cur = kind;
	g->rot = 0;
	g->px = SPAWN_X;
	g->py = (int8_t)-top_row(blk_shapes[kind - 1][0]);
	g->fall_cnt = 0;
	g->lock_cnt = 0;
	g->lock_resets = 0;
	if (!blk_fits(g, kind, 0, g->px, g->py)) {
		g->state = BLK_OVER;
		return BLK_EV_OVER;
	}
	return BLK_EV_SPAWN;
}

static uint8_t spawn(struct blk_game *g)
{
	uint8_t kind = g->next;

	g->next = blk_bag_draw(g);
	g->hold_used = 0;
	g->pieces++;
	return place_new(g, kind);
}

void blk_init(struct blk_game *g, blk_rand_fn rand)
{
	uint32_t version = g->version;

	memset(g, 0, sizeof(*g));
	g->rand = rand;
	g->version = version + 1;
	g->level = 1;
	g->state = BLK_PLAY;
	g->ai_piece = 0xFFFF;
	g->next = blk_bag_draw(g);
	(void)spawn(g);
}

void blk_toggle_pause(struct blk_game *g)
{
	if (g->state == BLK_PLAY || g->state == BLK_CLEARING) {
		g->paused_from = g->state;
		g->state = BLK_PAUSED;
	} else if (g->state == BLK_PAUSED) {
		g->state = g->paused_from;
	}
	g->version++;
}

static bool on_floor(const struct blk_game *g)
{
	return !blk_fits(g, g->cur, g->rot, g->px, g->py + 1);
}

/* A successful move or rotation on the floor restarts the lock timer (limited). */
static void moved(struct blk_game *g)
{
	if (g->lock_cnt > 0 && g->lock_resets < BLK_LOCK_RESETS) {
		g->lock_cnt = 0;
		g->lock_resets++;
	}
}

static bool shift(struct blk_game *g, int dx)
{
	if (!blk_fits(g, g->cur, g->rot, g->px + dx, g->py)) {
		return false;
	}
	g->px = (int8_t)(g->px + dx);
	moved(g);
	return true;
}

static bool rotate(struct blk_game *g, int dir)
{
	uint8_t nr = (uint8_t)((g->rot + dir) & 3);

	for (size_t i = 0; i < sizeof(kicks) / sizeof(kicks[0]); i++) {
		int x = g->px + kicks[i][0], y = g->py + kicks[i][1];

		if (blk_fits(g, g->cur, nr, x, y)) {
			g->rot = nr;
			g->px = (int8_t)x;
			g->py = (int8_t)y;
			moved(g);
			return true;
		}
	}
	return false;
}

static uint8_t lock(struct blk_game *g)
{
	int8_t r[4], c[4];
	int n = blk_cells(blk_shapes[g->cur - 1][g->rot], r, c);
	bool above = false;
	uint32_t mask = 0;
	int full = 0;

	for (int i = 0; i < n; i++) {
		int y = g->py + r[i];

		if (y < 0) {
			above = true;
		} else {
			g->board[y][g->px + c[i]] = g->cur;
		}
	}
	g->cur = 0;
	if (above) {
		g->state = BLK_OVER;
		return BLK_EV_LOCK | BLK_EV_OVER;
	}
	for (int y = 0; y < BLK_H; y++) {
		bool f = true;

		for (int x = 0; x < BLK_W && f; x++) {
			f = g->board[y][x] != BLK_EMPTY;
		}
		if (f) {
			mask |= 1u << y;
			full++;
		}
	}
	if (full == 0) {
		return BLK_EV_LOCK | spawn(g);
	}
	{
		uint8_t ev = BLK_EV_LOCK | BLK_EV_CLEAR;
		uint8_t lvl;

		g->clear_mask = mask;
		g->last_lines = (uint8_t)full;
		g->score += (uint32_t)blk_clear_points[full] * g->level;
		g->lines = (uint16_t)(g->lines + full);
		g->cleared[full - 1]++;
		lvl = blk_level_for(g->lines);
		if (lvl != g->level) {
			g->level = lvl;
			ev |= BLK_EV_LEVEL;
		}
		g->anim = BLK_CLEAR_FRAMES;
		g->state = BLK_CLEARING;
		return ev;
	}
}

static void collapse(struct blk_game *g)
{
	int dst = BLK_H - 1;

	for (int src = BLK_H - 1; src >= 0; src--) {
		if (g->clear_mask & (1u << src)) {
			continue;
		}
		if (dst != src) {
			memcpy(g->board[dst], g->board[src], BLK_W);
		}
		dst--;
	}
	for (; dst >= 0; dst--) {
		memset(g->board[dst], BLK_EMPTY, BLK_W);
	}
	g->clear_mask = 0;
}

static uint8_t do_hold(struct blk_game *g)
{
	uint8_t k = g->cur;

	if (g->hold_used) {
		return 0;
	}
	if (g->hold == 0) {
		g->hold = k;
		(void)spawn(g);   /* counts as a new piece */
		g->hold_used = 1; /* ... but no second hold for it */
		return BLK_EV_MOVE | (g->state == BLK_OVER ? BLK_EV_OVER : BLK_EV_SPAWN);
	}
	g->cur = 0;
	{
		uint8_t ev = place_new(g, g->hold);

		g->hold = k;
		g->hold_used = 1;
		return BLK_EV_MOVE | ev;
	}
}

static uint8_t repeat_lr(struct blk_game *g, uint8_t held, uint8_t pressed)
{
	uint8_t ev = 0;

	if (pressed & (BLK_IN_LEFT | BLK_IN_RIGHT)) {
		/* a fresh press moves at once; the latest press wins */
		g->das_dir = (pressed & BLK_IN_RIGHT) ? BLK_IN_RIGHT : BLK_IN_LEFT;
		g->das_cnt = 0;
		if (shift(g, g->das_dir == BLK_IN_LEFT ? -1 : 1)) {
			ev |= BLK_EV_MOVE;
		}
		return ev;
	}
	if (g->das_dir == 0 || !(held & g->das_dir)) {
		/* released: continue with the other key if it is still held */
		g->das_dir = (held & BLK_IN_LEFT) ? BLK_IN_LEFT : (held & BLK_IN_RIGHT) ? BLK_IN_RIGHT : 0;
		g->das_cnt = 0;
		return 0;
	}
	if (g->das_cnt < 255) {
		g->das_cnt++;
	}
	if (g->das_cnt >= BLK_DAS_DELAY && ((g->das_cnt - BLK_DAS_DELAY) % BLK_DAS_REPEAT) == 0) {
		if (shift(g, g->das_dir == BLK_IN_LEFT ? -1 : 1)) {
			ev |= BLK_EV_MOVE;
		}
		if (g->das_cnt >= 250) {
			g->das_cnt = BLK_DAS_DELAY; /* keep repeating without overflow */
		}
	}
	return ev;
}

static uint8_t step_play(struct blk_game *g, uint8_t held, uint8_t pressed)
{
	uint8_t ev = 0;
	bool fell = false;

	if (pressed & BLK_IN_HOLD) {
		ev |= do_hold(g);
		if (g->state != BLK_PLAY) {
			return ev;
		}
	}
	if ((pressed & BLK_IN_ROT) && rotate(g, 1)) {
		ev |= BLK_EV_MOVE;
	}
	if ((pressed & BLK_IN_ROTL) && rotate(g, -1)) {
		ev |= BLK_EV_MOVE;
	}
	ev |= repeat_lr(g, held, pressed);
	if (pressed & BLK_IN_DROP) {
		int gy = blk_ghost_y(g);

		g->score += 2u * (uint32_t)(gy - g->py);
		g->py = (int8_t)gy;
		return ev | BLK_EV_MOVE | lock(g);
	}
	if ((held | pressed) & BLK_IN_DOWN) {
		/* soft drop: a row every frame, 1 point per row */
		if (blk_fits(g, g->cur, g->rot, g->px, g->py + 1)) {
			g->py++;
			g->score++;
			fell = true;
		}
		g->fall_cnt = 0;
	} else if (++g->fall_cnt >= blk_gravity[g->level - 1]) {
		g->fall_cnt = 0;
		if (blk_fits(g, g->cur, g->rot, g->px, g->py + 1)) {
			g->py++;
			fell = true;
		}
	}
	if (fell) {
		ev |= BLK_EV_MOVE;
	}
	if (on_floor(g)) {
		if (++g->lock_cnt >= BLK_LOCK_FRAMES) {
			ev |= lock(g);
		}
	} else {
		g->lock_cnt = 0;
	}
	return ev;
}

uint8_t blk_step(struct blk_game *g, uint8_t held, uint8_t pressed)
{
	uint8_t ev = 0;

	switch (g->state) {
	case BLK_PLAY:
		g->frames++;
		ev = step_play(g, held, pressed);
		break;
	case BLK_CLEARING:
		g->frames++;
		/* keep the key repeat state current, but nothing moves */
		if (pressed & (BLK_IN_LEFT | BLK_IN_RIGHT)) {
			g->das_dir = (pressed & BLK_IN_RIGHT) ? BLK_IN_RIGHT : BLK_IN_LEFT;
			g->das_cnt = 0;
		}
		g->version++; /* the rows flash */
		if (--g->anim == 0) {
			collapse(g);
			g->state = BLK_PLAY;
			ev = spawn(g);
		}
		break;
	default:
		return 0;
	}
	if (ev) {
		g->version++;
	}
	return ev;
}

/* ------------------------------------------------------------ autopilot --- */

/*
 * The search works on row bitmasks (bit c = column c), so testing a
 * placement and scoring a board are a few word operations per row: the
 * whole search for one piece (up to 4 x 13 placements) takes a few frames'
 * worth of 68000 time at most, once per piece.
 */
#define FULL_ROW ((1u << BLK_W) - 1u)

/* nibble (bit 3 = box column 0) -> mask with bit c = box column c */
static const uint8_t rev4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
static const uint8_t pop10[32] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4,
				  1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5};

static inline int popcount10(uint16_t v)
{
	return pop10[v & 31] + pop10[(v >> 5) & 31];
}

struct shape_rows {
	uint8_t row[4]; /* bit c = box column c */
	int8_t minc, maxc;
};

static void shape_rows(uint16_t m, struct shape_rows *s)
{
	uint8_t all = 0;

	for (int r = 0; r < 4; r++) {
		s->row[r] = rev4[(m >> (12 - 4 * r)) & 0xF];
		all |= s->row[r];
	}
	s->minc = 0;
	while (!(all & (1u << s->minc))) {
		s->minc++;
	}
	s->maxc = 3;
	while (!(all & (1u << s->maxc))) {
		s->maxc--;
	}
}

static inline uint16_t shifted(uint8_t row, int x)
{
	return x >= 0 ? (uint16_t)(row << x) : (uint16_t)(row >> -x);
}

static bool occ_fits(const uint16_t *occ, const struct shape_rows *s, int x, int y)
{
	if (x + s->minc < 0 || x + s->maxc >= BLK_W) {
		return false;
	}
	for (int r = 0; r < 4; r++) {
		int row = y + r;

		if (s->row[r] == 0) {
			continue;
		}
		if (row >= BLK_H) {
			return false;
		}
		if (row >= 0 && (occ[row] & shifted(s->row[r], x))) {
			return false;
		}
	}
	return true;
}

/*
 * Board score after placing a piece: completed rows are good; height, holes
 * (empty cells under a filled one) and bumpiness (height steps between
 * neighbour columns) are bad. Full rows count as removed.
 */
static int32_t evaluate(const uint16_t *occ, int top)
{
	int h[BLK_W] = {0};
	int32_t holes = 0, agg = 0, bump = 0, lines = 0, kept;
	uint16_t roof = 0;
	int depth = top; /* rows above top are empty (so not full either) */

	for (int y = top; y < BLK_H; y++) {
		lines += occ[y] == FULL_ROW;
	}
	kept = BLK_H - lines;
	for (int y = top; y < BLK_H; y++) {
		uint16_t o = occ[y], fresh;

		if (o == FULL_ROW) {
			continue;
		}
		depth++;
		holes += popcount10((uint16_t)(~o & roof & FULL_ROW));
		fresh = (uint16_t)(o & ~roof);
		if (fresh) {
			for (int c = 0; c < BLK_W; c++) {
				if (fresh & (1u << c)) {
					h[c] = kept - depth + 1;
				}
			}
			roof |= o;
		}
	}
	for (int c = 0; c < BLK_W; c++) {
		agg += h[c];
		if (c > 0) {
			bump += h[c] > h[c - 1] ? h[c] - h[c - 1] : h[c - 1] - h[c];
		}
	}
	return 76 * lines - 51 * agg - 36 * holes - 18 * bump;
}

/*
 * Try the columns of one half (0 = left, 1 = right) of the well for one
 * rotation; keep the best in ai_best/ai_x/ai_rot.
 */
static void plan_rotation(struct blk_game *g, uint8_t rot, int half)
{
	uint16_t occ[BLK_H];
	int8_t col_top[BLK_W]; /* first filled row of each column, BLK_H if none */
	int8_t bottom[4];      /* lowest box row of the shape per box column, -1 if none */
	struct shape_rows s;
	int stack_top = BLK_H;

	for (int x = 0; x < BLK_W; x++) {
		col_top[x] = BLK_H;
	}
	for (int y = BLK_H - 1; y >= 0; y--) {
		uint16_t o = 0;

		for (int x = 0; x < BLK_W; x++) {
			if (g->board[y][x] != BLK_EMPTY) {
				o |= (uint16_t)(1u << x);
				col_top[x] = (int8_t)y;
			}
		}
		occ[y] = o;
		if (o) {
			stack_top = y;
		}
	}
	shape_rows(blk_shapes[g->cur - 1][rot], &s);
	for (int c = 0; c < 4; c++) {
		bottom[c] = -1;
		for (int r = 0; r < 4; r++) {
			if (s.row[r] & (1u << c)) {
				bottom[c] = (int8_t)r;
			}
		}
	}
	for (int x = -s.minc; x + s.maxc < BLK_W; x++) {
		uint16_t saved[4];
		int y0 = g->py, y = BLK_H, top;

		if ((x + s.minc < BLK_W / 2) != (half == 0)) {
			continue;
		}
		bool straight = true;
		int32_t sc;

		if (!occ_fits(occ, &s, x, y0)) {
			continue;
		}
		/* straight drop: the landing row follows from the column tops */
		for (int c = 0; c < 4; c++) {
			int land;

			if (bottom[c] < 0) {
				continue;
			}
			if (col_top[x + c] <= y0 + bottom[c]) {
				straight = false; /* overhang above: walk down */
				break;
			}
			land = col_top[x + c] - 1 - bottom[c];
			y = land < y ? land : y;
		}
		if (!straight || !occ_fits(occ, &s, x, y)) {
			y = y0;
			while (occ_fits(occ, &s, x, y + 1)) {
				y++;
			}
		}
		top = y < stack_top ? (y < 0 ? 0 : y) : stack_top;
		for (int r = 0; r < 4; r++) {
			if (y + r >= 0 && y + r < BLK_H) {
				saved[r] = occ[y + r];
				occ[y + r] |= shifted(s.row[r], x);
			}
		}
		sc = evaluate(occ, top);
		for (int r = 0; r < 4; r++) {
			if (y + r >= 0 && y + r < BLK_H) {
				occ[y + r] = saved[r];
			}
		}
		if (sc > g->ai_best) {
			g->ai_best = sc;
			g->ai_x = (int8_t)x;
			g->ai_rot = rot;
		}
	}
}

uint8_t blk_autopilot(struct blk_game *g)
{
	uint8_t nrot;

	if (g->state != BLK_PLAY || g->cur == 0) {
		return 0;
	}
	if (g->ai_piece != g->pieces) {
		g->ai_piece = g->pieces;
		g->ai_stage = 0;
		g->ai_best = INT32_MIN;
		g->ai_x = g->px;
		g->ai_rot = g->rot;
	}
	nrot = g->cur == BLK_O ? 1 : 4;
	if (g->ai_stage < 2 * nrot) {
		/* one half of the columns of one rotation per call */
		plan_rotation(g, g->ai_stage >> 1, g->ai_stage & 1);
		g->ai_stage++;
		return 0;
	}
	if (g->rot != g->ai_rot) {
		return BLK_IN_ROT;
	}
	if (g->px < g->ai_x) {
		return BLK_IN_RIGHT;
	}
	if (g->px > g->ai_x) {
		return BLK_IN_LEFT;
	}
	return BLK_IN_DROP;
}
