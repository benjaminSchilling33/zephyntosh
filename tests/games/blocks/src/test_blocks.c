/*
 * Unit tests of the zblocks game logic (<mac/blocks.h>): shapes, movement
 * and walls, key repeat, rotation with kicks, collision, gravity and level
 * speed, lock delay, row clears (single, four, split rows), scoring, level
 * up, game over, hold, pause, the bag randomiser and the autopilot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/ztest.h>
#include <mac/blocks.h>

static struct blk_game g;
static uint32_t rng_state;

static uint32_t test_rand(void)
{
	uint32_t x = rng_state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	rng_state = 12345;
	blk_init(&g, test_rand);
}

ZTEST_SUITE(blocks, NULL, NULL, before, NULL, NULL);

/* Replace the falling piece. */
static void put(uint8_t kind, uint8_t rot, int x, int y)
{
	g.cur = kind;
	g.rot = rot;
	g.px = (int8_t)x;
	g.py = (int8_t)y;
	g.lock_cnt = 0;
	g.fall_cnt = 0;
	g.lock_resets = 0;
	g.state = BLK_PLAY;
}

static void fill_row(int y, uint8_t kind, uint16_t holes)
{
	for (int x = 0; x < BLK_W; x++) {
		g.board[y][x] = (holes & (1u << x)) ? BLK_EMPTY : kind;
	}
}

/* step n frames with nothing held; returns OR of events */
static uint8_t idle(int n)
{
	uint8_t ev = 0;

	while (n-- > 0) {
		ev |= blk_step(&g, 0, 0);
	}
	return ev;
}

static int leftmost(void)
{
	int8_t r[4], c[4];
	int n = blk_cells(blk_shapes[g.cur - 1][g.rot], r, c), m = 9;

	for (int i = 0; i < n; i++) {
		m = MIN(m, g.px + c[i]);
	}
	return m;
}

static int rightmost(void)
{
	int8_t r[4], c[4];
	int n = blk_cells(blk_shapes[g.cur - 1][g.rot], r, c), m = 0;

	for (int i = 0; i < n; i++) {
		m = MAX(m, g.px + c[i]);
	}
	return m;
}

ZTEST(blocks, test_shapes)
{
	int8_t r[4], c[4];

	for (int k = 0; k < BLK_KINDS; k++) {
		for (int rot = 0; rot < 4; rot++) {
			zassert_equal(blk_cells(blk_shapes[k][rot], r, c), 4, "kind %d rot %d", k, rot);
		}
		/* the 4x4 rotations are all different except for O */
		if (k + 1 != BLK_O) {
			zassert_not_equal(blk_shapes[k][0], blk_shapes[k][1]);
		}
	}
}

ZTEST(blocks, test_init)
{
	int8_t r[4], c[4];
	int n, top = 9;

	zassert_equal(g.state, BLK_PLAY);
	zassert_equal(g.level, 1);
	zassert_equal(g.score, 0);
	zassert_equal(g.lines, 0);
	zassert_equal(g.pieces, 1);
	zassert_true(g.cur >= 1 && g.cur <= BLK_KINDS);
	zassert_true(g.next >= 1 && g.next <= BLK_KINDS);
	zassert_equal(g.hold, 0);
	for (int y = 0; y < BLK_H; y++) {
		for (int x = 0; x < BLK_W; x++) {
			zassert_equal(g.board[y][x], BLK_EMPTY);
		}
	}
	/* the new piece's top row is the well's top row */
	n = blk_cells(blk_shapes[g.cur - 1][0], r, c);
	for (int i = 0; i < n; i++) {
		top = MIN(top, g.py + r[i]);
	}
	zassert_equal(top, 0);
	zassert_equal(g.px, 3);
}

ZTEST(blocks, test_walls)
{
	for (int k = 1; k <= BLK_KINDS; k++) {
		for (int rot = 0; rot < 4; rot++) {
			put((uint8_t)k, (uint8_t)rot, 3, 5);
			for (int i = 0; i < 12; i++) {
				blk_step(&g, BLK_IN_LEFT, BLK_IN_LEFT);
				blk_step(&g, 0, 0);
			}
			zassert_equal(leftmost(), 0, "kind %d rot %d", k, rot);
			for (int i = 0; i < 12; i++) {
				blk_step(&g, BLK_IN_RIGHT, BLK_IN_RIGHT);
				blk_step(&g, 0, 0);
			}
			zassert_equal(rightmost(), BLK_W - 1, "kind %d rot %d", k, rot);
		}
	}
}

ZTEST(blocks, test_key_repeat)
{
	int x0, moves[40];

	put(BLK_T, 0, 0, 2);
	g.level = BLK_MAX_LEVEL; /* gravity does not matter: it only moves down */
	g.board[BLK_H - 1][0] = 0;
	x0 = g.px;
	/* press and hold Right: move at once, then after the delay every 2nd frame */
	blk_step(&g, BLK_IN_RIGHT, BLK_IN_RIGHT);
	zassert_equal(g.px, x0 + 1);
	put(BLK_T, 0, g.px, 2);
	for (int i = 0; i < 12; i++) {
		int before = g.px;

		g.py = 2; /* stay in the air */
		blk_step(&g, BLK_IN_RIGHT, 0);
		moves[i] = g.px - before;
	}
	/* frames 1..6 after the press: no move; frame 7: move; then every 2 */
	for (int i = 0; i < BLK_DAS_DELAY - 1; i++) {
		zassert_equal(moves[i], 0, "frame %d", i + 1);
	}
	zassert_equal(moves[BLK_DAS_DELAY - 1], 1);
	zassert_equal(moves[BLK_DAS_DELAY], 0);
	zassert_equal(moves[BLK_DAS_DELAY + 1], 1);
	/* released: stops */
	x0 = g.px;
	g.py = 2;
	blk_step(&g, 0, 0);
	blk_step(&g, 0, 0);
	zassert_equal(g.px, x0);
	/* Left pressed while Right is still held: Left wins, then Right resumes after release */
	put(BLK_T, 0, 4, 2);
	blk_step(&g, BLK_IN_RIGHT, BLK_IN_RIGHT);
	zassert_equal(g.px, 5);
	blk_step(&g, BLK_IN_RIGHT | BLK_IN_LEFT, BLK_IN_LEFT);
	zassert_equal(g.px, 4);
	zassert_equal(g.das_dir, BLK_IN_LEFT);
	blk_step(&g, BLK_IN_RIGHT, 0);
	zassert_equal(g.das_dir, BLK_IN_RIGHT);
	/* a tap shorter than a frame (pressed, not held) still moves once */
	put(BLK_T, 0, 4, 2);
	blk_step(&g, 0, BLK_IN_LEFT);
	zassert_equal(g.px, 3);
}

ZTEST(blocks, test_rotate)
{
	uint8_t r0;

	put(BLK_T, 0, 4, 5);
	r0 = g.rot;
	for (int i = 0; i < 4; i++) {
		blk_step(&g, 0, BLK_IN_ROT);
		zassert_equal(g.rot, (r0 + i + 1) & 3);
	}
	blk_step(&g, 0, BLK_IN_ROTL);
	zassert_equal(g.rot, 3);
	zassert_equal(g.px, 4);
}

ZTEST(blocks, test_rotate_wall_kick)
{
	/* vertical I against the left wall (cells in box column 2 -> px = -2) */
	put(BLK_I, 1, -2, 5);
	zassert_true(blk_fits(&g, BLK_I, 1, -2, 5));
	blk_step(&g, 0, BLK_IN_ROT); /* to horizontal: needs columns 0..3 */
	zassert_equal(g.rot, 2);
	zassert_equal(leftmost(), 0);
	zassert_equal(rightmost(), 3);
	/* against the right wall (box column 1 -> px = 8) */
	put(BLK_I, 3, 8, 5);
	zassert_equal(rightmost(), BLK_W - 1);
	blk_step(&g, 0, BLK_IN_ROT);
	zassert_equal(g.rot, 0);
	zassert_equal(rightmost(), BLK_W - 1);
	zassert_equal(leftmost(), BLK_W - 4);
	/* on the floor: kicked up by one row */
	memset(g.board, 0, sizeof(g.board));
	put(BLK_I, 0, 3, BLK_H - 2); /* horizontal on the bottom row */
	fill_row(BLK_H - 1, BLK_S, 0x0F << 3);
	for (int x = 0; x < BLK_W; x++) {
		if (x < 3 || x > 6) {
			g.board[BLK_H - 2][x] = BLK_S;
		}
	}
	/* vertical needs rows 18-2..18+1 in column 5: blocked below -> up-kick or side */
	blk_step(&g, 0, BLK_IN_ROT);
	zassert_true(blk_fits(&g, g.cur, g.rot, g.px, g.py));
}

ZTEST(blocks, test_rotate_blocked)
{
	/* T in a pit just its size: no rotation fits */
	for (int y = 10; y < BLK_H; y++) {
		fill_row(y, BLK_J, 0);
	}
	fill_row(8, BLK_J, 0x07 << 3);  /* holes at columns 3..5 */
	fill_row(9, BLK_J, 1u << 4);    /* hole at column 4 */
	fill_row(7, BLK_J, 0);
	put(BLK_T, 2, 3, 7);            /* rot 2: box row 1 = cols 0..2, row 2 = col 1 */
	zassert_true(blk_fits(&g, BLK_T, 2, 3, 7));
	blk_step(&g, 0, BLK_IN_ROT);
	zassert_equal(g.rot, 2);
	blk_step(&g, 0, BLK_IN_ROTL);
	zassert_equal(g.rot, 2);
	zassert_equal(g.px, 3);
	zassert_equal(g.py, 7);
}

ZTEST(blocks, test_collision_stack)
{
	/* a column of blocks at x = 2 stops a piece moving left */
	for (int y = 0; y < BLK_H; y++) {
		g.board[y][2] = BLK_O;
	}
	put(BLK_O, 0, 3, 5); /* O occupies columns 4,5 */
	blk_step(&g, BLK_IN_LEFT, BLK_IN_LEFT);
	zassert_equal(leftmost(), 3);
	blk_step(&g, 0, 0);
	blk_step(&g, BLK_IN_LEFT, BLK_IN_LEFT);
	zassert_equal(leftmost(), 3, "must not enter the filled column");
	zassert_false(blk_fits(&g, BLK_O, 0, 1, 5));
	zassert_false(blk_fits(&g, BLK_O, 0, 3, BLK_H - 1), "below the floor");
	zassert_true(blk_fits(&g, BLK_O, 0, 3, -2), "above the well is free");
}

ZTEST(blocks, test_gravity_and_levels)
{
	uint8_t prev = 255;

	for (int l = 0; l < BLK_MAX_LEVEL; l++) {
		zassert_true(blk_gravity[l] >= 1 && blk_gravity[l] <= prev);
		prev = blk_gravity[l];
	}
	zassert_true(blk_gravity[0] > blk_gravity[BLK_MAX_LEVEL - 1]);
	zassert_equal(blk_level_for(0), 1);
	zassert_equal(blk_level_for(BLK_LINES_PER_LEVEL - 1), 1);
	zassert_equal(blk_level_for(BLK_LINES_PER_LEVEL), 2);
	zassert_equal(blk_level_for(10 * BLK_LINES_PER_LEVEL), 11);
	zassert_equal(blk_level_for(60000), BLK_MAX_LEVEL);

	for (int lvl = 1; lvl <= BLK_MAX_LEVEL; lvl++) {
		put(BLK_T, 0, 3, 0);
		g.level = (uint8_t)lvl;
		idle(blk_gravity[lvl - 1] - 1);
		zassert_equal(g.py, 0, "level %d: too early", lvl);
		idle(1);
		zassert_equal(g.py, 1, "level %d: one row after %d frames", lvl,
			      blk_gravity[lvl - 1]);
	}
}

ZTEST(blocks, test_soft_drop)
{
	put(BLK_T, 0, 3, 0);
	blk_step(&g, BLK_IN_DOWN, BLK_IN_DOWN);
	blk_step(&g, BLK_IN_DOWN, 0);
	blk_step(&g, BLK_IN_DOWN, 0);
	zassert_equal(g.py, 3);
	zassert_equal(g.score, 3, "1 point per soft-dropped row");
}

ZTEST(blocks, test_lock_delay_and_hard_drop)
{
	uint8_t ev;
	uint16_t p0;

	put(BLK_O, 0, 3, BLK_H - 2); /* on the floor */
	p0 = g.pieces;
	ev = idle(BLK_LOCK_FRAMES - 1);
	zassert_equal(g.cur, BLK_O);
	zassert_false(ev & BLK_EV_LOCK);
	/* a move on the floor restarts the timer */
	blk_step(&g, BLK_IN_LEFT, BLK_IN_LEFT);
	ev = idle(BLK_LOCK_FRAMES - 2);
	zassert_false(ev & BLK_EV_LOCK);
	ev = idle(2);
	zassert_true(ev & BLK_EV_LOCK);
	zassert_true(ev & BLK_EV_SPAWN);
	zassert_equal(g.pieces, p0 + 1);
	zassert_equal(g.board[BLK_H - 1][3], BLK_O);
	zassert_equal(g.board[BLK_H - 2][4], BLK_O);

	/* hard drop: 2 points per row, locks at once */
	put(BLK_I, 1, 5, 0); /* vertical in column 7: rows 0..3 */
	zassert_equal(blk_ghost_y(&g), BLK_H - 4);
	g.score = 0;
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_LOCK);
	zassert_equal(g.score, 2 * (BLK_H - 4));
	for (int y = BLK_H - 4; y < BLK_H; y++) {
		zassert_equal(g.board[y][7], BLK_I);
	}

	/* the lock timer resets are limited: stalling ends */
	put(BLK_O, 0, 3, BLK_H - 2);
	for (int i = 0; i < 200 && g.cur == BLK_O && g.py == BLK_H - 2; i++) {
		blk_step(&g, 0, (i & 1) ? BLK_IN_LEFT : BLK_IN_RIGHT);
	}
	zassert_true(g.cur != BLK_O || g.py != BLK_H - 2, "piece must lock eventually");
}

ZTEST(blocks, test_clear_single)
{
	uint8_t ev;

	fill_row(BLK_H - 1, BLK_L, 0x0F << 3); /* holes 3..6 */
	g.board[BLK_H - 2][0] = BLK_Z;         /* falls by one row */
	put(BLK_I, 0, 3, -1);
	g.score = 0;
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_CLEAR);
	zassert_equal(g.state, BLK_CLEARING);
	zassert_equal(g.clear_mask, 1u << (BLK_H - 1));
	zassert_equal(g.last_lines, 1);
	zassert_equal(g.lines, 1);
	zassert_equal(g.cleared[0], 1);
	zassert_equal(g.score, 2 * (BLK_H - 1) + blk_clear_points[1] * 1);
	zassert_equal(g.cur, 0, "no falling piece while rows flash");
	/* rows stay until the flash is over */
	ev = idle(BLK_CLEAR_FRAMES - 1);
	zassert_equal(g.state, BLK_CLEARING);
	zassert_equal(g.board[BLK_H - 1][9], BLK_L);
	ev = idle(1);
	zassert_true(ev & BLK_EV_SPAWN);
	zassert_equal(g.state, BLK_PLAY);
	zassert_equal(g.board[BLK_H - 1][0], BLK_Z);
	for (int x = 1; x < BLK_W; x++) {
		zassert_equal(g.board[BLK_H - 1][x], BLK_EMPTY);
	}
	zassert_equal(g.board[BLK_H - 2][0], BLK_EMPTY);
}

ZTEST(blocks, test_clear_four)
{
	uint8_t ev;

	for (int y = BLK_H - 4; y < BLK_H; y++) {
		fill_row(y, BLK_T, 1u << 9);
	}
	g.board[BLK_H - 5][1] = BLK_S;
	g.level = 3;
	g.score = 0;
	put(BLK_I, 1, 7, 0); /* vertical in column 9 */
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_CLEAR);
	zassert_equal(g.last_lines, 4);
	zassert_equal(g.cleared[3], 1);
	zassert_equal(g.clear_mask, 0xFu << (BLK_H - 4));
	zassert_equal(g.score, 2 * (BLK_H - 4) + 3 * blk_clear_points[4]);
	idle(BLK_CLEAR_FRAMES);
	zassert_equal(g.board[BLK_H - 1][1], BLK_S);
	for (int y = 0; y < BLK_H; y++) {
		for (int x = 0; x < BLK_W; x++) {
			if (!(y == BLK_H - 1 && x == 1)) {
				zassert_equal(g.board[y][x], BLK_EMPTY, "%d,%d", x, y);
			}
		}
	}
}

ZTEST(blocks, test_clear_split_rows)
{
	/* rows 17 and 19 complete, 18 has a hole in the middle */
	fill_row(BLK_H - 3, BLK_J, 1u << 0);
	fill_row(BLK_H - 2, BLK_J, (1u << 0) | (1u << 5));
	fill_row(BLK_H - 1, BLK_J, 1u << 0);
	g.board[BLK_H - 5][7] = BLK_Z;
	put(BLK_I, 1, -2, 0); /* vertical in column 0: rows 16..19 */
	blk_step(&g, 0, BLK_IN_DROP);
	zassert_equal(g.clear_mask, (1u << (BLK_H - 3)) | (1u << (BLK_H - 1)));
	zassert_equal(g.last_lines, 2);
	zassert_equal(g.score, 2 * (BLK_H - 4) + blk_clear_points[2]);
	idle(BLK_CLEAR_FRAMES);
	/* old row 18 is the bottom row now, old row 16 above it, old 15 above that */
	zassert_equal(g.board[BLK_H - 1][0], BLK_I);
	zassert_equal(g.board[BLK_H - 1][5], BLK_EMPTY);
	zassert_equal(g.board[BLK_H - 1][9], BLK_J);
	zassert_equal(g.board[BLK_H - 2][0], BLK_I);
	zassert_equal(g.board[BLK_H - 2][9], BLK_EMPTY);
	zassert_equal(g.board[BLK_H - 3][7], BLK_Z);
	zassert_equal(g.board[BLK_H - 4][7], BLK_EMPTY);
}

ZTEST(blocks, test_scoring_table_and_level_up)
{
	uint8_t ev;

	zassert_true(blk_clear_points[1] < blk_clear_points[2] &&
		     blk_clear_points[2] < blk_clear_points[3] &&
		     blk_clear_points[3] < blk_clear_points[4]);
	/* four rows are worth more than four singles */
	zassert_true(blk_clear_points[4] > 4 * blk_clear_points[1]);

	g.lines = BLK_LINES_PER_LEVEL - 1;
	g.level = 1;
	fill_row(BLK_H - 1, BLK_L, 0x0F << 3);
	put(BLK_I, 0, 3, BLK_H - 2);
	g.score = 0;
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_LEVEL);
	zassert_equal(g.level, 2);
	zassert_equal(g.score, blk_clear_points[1] * 1, "scored at the old level");
}

ZTEST(blocks, test_game_over_spawn)
{
	uint8_t ev;

	/* stack up to row 2 without full rows (column 9 empty) */
	for (int y = 2; y < BLK_H; y++) {
		fill_row(y, BLK_Z, 1u << 9);
	}
	put(BLK_T, 0, 3, 0);
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_LOCK);
	zassert_true(ev & BLK_EV_OVER, "next piece cannot appear");
	zassert_equal(g.state, BLK_OVER);
	/* nothing happens any more */
	zassert_equal(blk_step(&g, BLK_IN_LEFT, BLK_IN_DROP), 0);
	blk_toggle_pause(&g);
	zassert_equal(g.state, BLK_OVER);
	/* a new game starts clean */
	blk_init(&g, test_rand);
	zassert_equal(g.state, BLK_PLAY);
	zassert_equal(g.board[BLK_H - 1][0], BLK_EMPTY);
	zassert_equal(g.score, 0);
}

ZTEST(blocks, test_game_over_lock_above)
{
	uint8_t ev;

	for (int y = 1; y < BLK_H; y++) {
		fill_row(y, BLK_Z, 1u << 0);
	}
	put(BLK_I, 1, 3, -3); /* vertical in column 5, rows -3..0 */
	ev = blk_step(&g, 0, BLK_IN_DROP);
	zassert_true(ev & BLK_EV_OVER);
	zassert_equal(g.state, BLK_OVER);
}

ZTEST(blocks, test_hold)
{
	uint8_t first = g.cur, second = g.next;

	blk_step(&g, 0, BLK_IN_HOLD);
	zassert_equal(g.hold, first);
	zassert_equal(g.cur, second);
	/* only once per piece */
	blk_step(&g, 0, BLK_IN_HOLD);
	zassert_equal(g.hold, first);
	zassert_equal(g.cur, second);
	/* after it locks, hold swaps */
	blk_step(&g, 0, BLK_IN_DROP);
	{
		uint8_t now = g.cur;

		blk_step(&g, 0, BLK_IN_HOLD);
		zassert_equal(g.cur, first);
		zassert_equal(g.hold, now);
		zassert_equal(g.px, 3);
		zassert_equal(g.rot, 0);
	}
}

ZTEST(blocks, test_pause)
{
	int8_t y;
	uint32_t f;

	put(BLK_T, 0, 3, 0);
	blk_toggle_pause(&g);
	zassert_equal(g.state, BLK_PAUSED);
	y = g.py;
	f = g.frames;
	for (int i = 0; i < 100; i++) {
		zassert_equal(blk_step(&g, BLK_IN_DOWN, BLK_IN_LEFT | BLK_IN_DROP), 0);
	}
	zassert_equal(g.py, y);
	zassert_equal(g.px, 3);
	zassert_equal(g.frames, f);
	blk_toggle_pause(&g);
	zassert_equal(g.state, BLK_PLAY);
	blk_step(&g, 0, BLK_IN_LEFT);
	zassert_equal(g.px, 2);

	/* pause while rows flash resumes the flash */
	g.state = BLK_CLEARING;
	g.anim = 3;
	blk_toggle_pause(&g);
	blk_toggle_pause(&g);
	zassert_equal(g.state, BLK_CLEARING);
}

ZTEST(blocks, test_bag)
{
	static uint32_t count[BLK_KINDS + 1], first[BLK_KINDS + 1];
	const int bags = 7000;

	memset(count, 0, sizeof(count));
	memset(first, 0, sizeof(first));
	g.bag_n = 0;
	for (int b = 0; b < bags; b++) {
		uint8_t seen = 0;

		for (int i = 0; i < BLK_KINDS; i++) {
			uint8_t k = blk_bag_draw(&g);

			zassert_true(k >= 1 && k <= BLK_KINDS);
			zassert_false(seen & (1u << k), "kind twice in one bag");
			seen |= (uint8_t)(1u << k);
			count[k]++;
			if (i == 0) {
				first[k]++;
			}
		}
	}
	for (int k = 1; k <= BLK_KINDS; k++) {
		zassert_equal(count[k], (uint32_t)bags);
		/* the first piece of a bag is uniform: 1000 +- 15% */
		zassert_within(first[k], (uint32_t)bags / BLK_KINDS, bags / BLK_KINDS * 15 / 100,
			       "kind %d first %u times", k, first[k]);
	}
}

ZTEST(blocks, test_version_changes)
{
	uint32_t v = g.version;

	put(BLK_T, 0, 3, 3);
	blk_step(&g, 0, BLK_IN_LEFT);
	zassert_true(g.version != v);
	v = g.version;
	blk_step(&g, 0, 0); /* nothing visible happens on most frames */
	zassert_equal(g.version, v);
}

ZTEST(blocks, test_autopilot)
{
	int frames = 0;

	/* plans every frame, one press per two frames, like `zblocks demo` */
	while (g.state != BLK_OVER && g.pieces < 300 && frames < 100000) {
		uint8_t in = blk_autopilot(&g);

		if (frames & 1) {
			in = 0;
		}

		blk_step(&g, 0, in);
		frames++;
	}
	zassert_equal(g.state != BLK_OVER, true, "autopilot lost after %u pieces", g.pieces);
	zassert_true(g.lines >= 100, "only %u lines from 300 pieces", g.lines);
	TC_PRINT("autopilot: %u pieces, %u lines, score %u, level %u, %d frames\n", g.pieces,
		 g.lines, g.score, g.level, frames);
}
