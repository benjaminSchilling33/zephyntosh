/*
 * Unit tests of the zsnake game logic (<mac/snake.h>): movement, turn
 * queue, reversal rule, growth, wall and self collision, wrap mode, food
 * never on the snake, bonus star, win on a full board, speed curve,
 * states, autopilot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/ztest.h>
#include <mac/snake.h>

static struct snake g;

#define W SNAKE_MAX_W
#define H SNAKE_MAX_H
#define C(x, y) ((uint16_t)((y) * g.w + (x)))
#define HX() (snake_head(&g) % g.w)
#define HY() (snake_head(&g) / g.w)

static void before(void *f)
{
	ARG_UNUSED(f);
	snake_init(&g, W, H, 0, NULL, 12345);
}

ZTEST_SUITE(snake, NULL, NULL, before, NULL, NULL);

/* Body from cells[0] = tail to cells[n-1] = head; food moved out of the way. */
static void set_body(const uint16_t *cells, int n, uint8_t dir)
{
	memset(g.occ, 0, sizeof(g.occ));
	g.head_i = (uint16_t)(n - 1);
	for (int i = 0; i < n; i++) {
		g.body[i] = cells[i];
		g.occ[cells[i] >> 3] |= (uint8_t)(1u << (cells[i] & 7));
	}
	g.len = (uint16_t)n;
	g.dir = dir;
	g.nq = 0;
	g.grow = 0;
	g.bonus = SNAKE_NONE;
	g.state = SNAKE_PLAY;
	snake_place_food(&g);
}

/* Check the ring buffer against the bitmap and the length. */
static void check_consistent(void)
{
	int n = 0;

	for (int i = 0; i < g.len; i++) {
		zassert_true(snake_occupied(&g, snake_cell(&g, i)), "cell %d not in the bitmap", i);
	}
	for (int c = 0; c < g.w * g.h; c++) {
		n += snake_occupied(&g, (uint16_t)c);
	}
	zassert_equal(n, g.len, "bitmap %d cells, len %d", n, g.len);
	if (g.food != SNAKE_NONE) {
		zassert_false(snake_occupied(&g, g.food), "food on the snake");
		zassert_not_equal(g.food, g.bonus, "food on the star");
	}
	if (g.bonus != SNAKE_NONE) {
		zassert_false(snake_occupied(&g, g.bonus), "star on the snake");
	}
}

ZTEST(snake, test_init)
{
	zassert_equal(g.w, W);
	zassert_equal(g.h, H);
	zassert_equal(g.state, SNAKE_READY);
	zassert_equal(g.len, SNAKE_START_LEN);
	zassert_equal(g.dir, SNAKE_RIGHT);
	zassert_equal(HX(), W / 2 - SNAKE_START_LEN / 2 + SNAKE_START_LEN - 1);
	zassert_equal(HY(), H / 2);
	for (int i = 1; i < g.len; i++) {
		zassert_equal(snake_cell(&g, i), snake_head(&g) - i, "straight, heading right");
	}
	zassert_not_equal(g.food, SNAKE_NONE);
	check_consistent();
	/* nothing moves before the start */
	zassert_equal(snake_step(&g), 0);
	zassert_equal(snake_tick(&g), 0);
	zassert_equal(HX(), W / 2 + 1);
	/* sizes are clamped */
	snake_init(&g, 1000, 1, 0, NULL, 0);
	zassert_equal(g.w, W);
	zassert_equal(g.h, 4);
	zassert_not_equal(g.rng, 0, "seed 0 must not break xorshift");
}

ZTEST(snake, test_move)
{
	uint16_t h0 = snake_head(&g), t0 = snake_cell(&g, g.len - 1);

	g.food = C(0, 0);
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	zassert_equal(snake_step(&g), SNAKE_EV_STEP);
	zassert_equal(snake_head(&g), h0 + 1);
	zassert_equal(g.prev_head, h0, "old head becomes the neck");
	zassert_equal(g.freed, t0, "tail cell freed");
	zassert_equal(g.len, SNAKE_START_LEN);
	zassert_false(snake_occupied(&g, t0));
	zassert_equal(g.steps, 1);
	check_consistent();
	/* down, left, up: a square back to the start column */
	zassert_true(snake_turn(&g, SNAKE_DOWN));
	snake_step(&g);
	zassert_equal(snake_head(&g), h0 + 1 + W);
	zassert_true(snake_turn(&g, SNAKE_LEFT));
	snake_step(&g);
	snake_step(&g);
	zassert_equal(snake_head(&g), h0 - 1 + W);
	zassert_true(snake_turn(&g, SNAKE_UP));
	snake_step(&g);
	zassert_equal(snake_head(&g), h0 - 1);
	zassert_equal(g.state, SNAKE_PLAY);
	check_consistent();
	/* the ring buffer wraps around: thousands of steps in a square */
	for (int i = 0; i < 3000; i++) {
		static const uint8_t dirs[4] = {SNAKE_RIGHT, SNAKE_DOWN, SNAKE_LEFT, SNAKE_UP};

		if (i % 6 == 0) {
			snake_turn(&g, dirs[(i / 6) & 3]);
		}
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, 0, "step %d", i);
	}
	check_consistent();
}

ZTEST(snake, test_turn_queue)
{
	uint16_t h0 = snake_head(&g);

	g.food = C(0, 0);
	snake_space(&g);
	/* quick double tap within one step: up, then left */
	zassert_true(snake_turn(&g, SNAKE_UP));
	zassert_true(snake_turn(&g, SNAKE_LEFT));
	zassert_false(snake_turn(&g, SNAKE_DOWN), "queue holds two turns");
	zassert_equal(g.nq, 2);
	snake_step(&g);
	zassert_equal(g.dir, SNAKE_UP);
	zassert_equal(snake_head(&g), h0 - W);
	snake_step(&g);
	zassert_equal(g.dir, SNAKE_LEFT);
	zassert_equal(snake_head(&g), h0 - W - 1);
	zassert_equal(g.nq, 0);
	/* no turn queued: straight on */
	snake_step(&g);
	zassert_equal(snake_head(&g), h0 - W - 2);
	/* the direction it already has is not queued */
	zassert_false(snake_turn(&g, SNAKE_LEFT));
	zassert_equal(g.nq, 0);
}

ZTEST(snake, test_no_reversal)
{
	uint16_t h0 = snake_head(&g);

	g.food = C(0, 0);
	snake_space(&g);
	zassert_false(snake_turn(&g, SNAKE_LEFT), "180 degrees into the neck");
	snake_step(&g);
	zassert_equal(snake_head(&g), h0 + 1);
	/* reversal is checked against the last queued turn */
	zassert_true(snake_turn(&g, SNAKE_UP));
	zassert_false(snake_turn(&g, SNAKE_DOWN));
	zassert_true(snake_turn(&g, SNAKE_LEFT), "left after up is fine");
	snake_step(&g);
	snake_step(&g);
	zassert_equal(g.state, SNAKE_PLAY, "no crash into the neck");
	zassert_equal(snake_head(&g), h0 + 1 - W - 1);
	/* in READY: a reversal does not start the game */
	snake_reset(&g);
	zassert_false(snake_turn(&g, SNAKE_LEFT));
	zassert_equal(g.state, SNAKE_READY);
	zassert_true(snake_turn(&g, SNAKE_UP));
	zassert_equal(g.state, SNAKE_PLAY, "an arrow starts the game");
	snake_reset(&g);
	snake_turn(&g, SNAKE_RIGHT);
	zassert_equal(g.state, SNAKE_PLAY, "the arrow of the current direction starts too");
}

ZTEST(snake, test_grow)
{
	uint16_t h0 = snake_head(&g), t0 = snake_cell(&g, g.len - 1);
	uint8_t ev;

	g.food = h0 + 1;
	snake_space(&g);
	ev = snake_step(&g);
	zassert_equal(ev & SNAKE_EV_EAT, SNAKE_EV_EAT);
	zassert_equal(g.score, SNAKE_FOOD_POINTS);
	zassert_equal(g.high, SNAKE_FOOD_POINTS);
	zassert_equal(g.eaten, 1);
	zassert_equal(g.grow, 1);
	zassert_not_equal(g.food, h0 + 1, "new food placed");
	zassert_equal(g.freed, t0, "the eating step still moves the tail");
	zassert_equal(g.len, SNAKE_START_LEN);
	check_consistent();
	g.food = C(0, 0);
	t0 = snake_cell(&g, g.len - 1);
	/* next step: the tail stays, the snake is one longer */
	ev = snake_step(&g);
	zassert_equal(g.len, SNAKE_START_LEN + 1);
	zassert_equal(g.freed, SNAKE_NONE);
	zassert_true(snake_occupied(&g, t0));
	zassert_equal(g.grow, 0);
	snake_step(&g);
	zassert_equal(g.len, SNAKE_START_LEN + 1);
	zassert_equal(g.freed, t0);
	check_consistent();
}

ZTEST(snake, test_walls)
{
	int steps = 0;
	uint16_t last = SNAKE_NONE;

	g.food = C(0, 0);
	snake_space(&g);
	while (g.state == SNAKE_PLAY && steps < 100) {
		last = snake_head(&g);
		snake_step(&g);
		steps++;
	}
	zassert_equal(g.state, SNAKE_OVER);
	zassert_equal(HX(), W - 1, "head stays at the wall");
	zassert_equal(snake_head(&g), last);
	zassert_equal(steps, W - 1 - (W / 2 + 1) + 1);
	zassert_equal(snake_step(&g), 0, "no steps when over");
	/* the top wall */
	snake_reset(&g);
	g.food = C(0, 0);
	snake_turn(&g, SNAKE_UP);
	for (int i = 0; i < H / 2; i++) {
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, 0);
	}
	zassert_equal(HY(), 0);
	zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE);
	/* the left and bottom walls */
	{
		uint16_t b[3] = {C(2, H - 1), C(1, H - 1), C(0, H - 1)};

		set_body(b, 3, SNAKE_LEFT);
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE);
		set_body(b, 3, SNAKE_LEFT);
		snake_turn(&g, SNAKE_DOWN);
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE);
	}
}

ZTEST(snake, test_self)
{
	/* a 5-cell hook (10,10) (11,10) (12,10) (12,9) head (11,9): down is body */
	uint16_t b[5] = {C(10, 10), C(11, 10), C(12, 10), C(12, 9), C(11, 9)};

	set_body(b, 5, SNAKE_LEFT);
	g.food = C(0, 0);
	snake_turn(&g, SNAKE_DOWN);
	zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE, "(11,10) is body");
	zassert_equal(g.state, SNAKE_OVER);
	check_consistent();

	/* a 2x2 ring: the head may follow the tail into the cell it leaves */
	{
		uint16_t r[4] = {C(5, 5), C(6, 5), C(6, 6), C(5, 6)};

		set_body(r, 4, SNAKE_LEFT);
		g.food = C(0, 0);
		for (int i = 0; i < 20; i++) {
			snake_turn(&g, (uint8_t)((SNAKE_UP + i) & 3));
			zassert_equal(snake_step(&g) & SNAKE_EV_DIE, 0, "chasing the tail, step %d",
				      i);
			zassert_equal(g.freed, SNAKE_NONE, "the head took the tail's cell");
		}
		check_consistent();
		/* ... but not while growing: the tail stays */
		set_body(r, 4, SNAKE_LEFT);
		g.food = C(0, 0);
		g.grow = 1;
		snake_turn(&g, SNAKE_UP);
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE);
	}
}

ZTEST(snake, test_wrap)
{
	snake_init(&g, W, H, SNAKE_F_WRAP, NULL, 7);
	g.food = C(0, 0);
	snake_space(&g);
	for (int i = 0; i < W; i++) {
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, 0, "step %d", i);
	}
	zassert_equal(HX(), W / 2 + 1, "once around: same column");
	zassert_equal(HY(), H / 2);
	/* through the top to the bottom row */
	snake_turn(&g, SNAKE_UP);
	for (int i = 0; i <= H / 2; i++) {
		snake_step(&g);
	}
	zassert_equal(HY(), H - 1);
	zassert_equal(g.state, SNAKE_PLAY);
	/* left edge -> right edge */
	{
		uint16_t b[3] = {C(2, 3), C(1, 3), C(0, 3)};

		set_body(b, 3, SNAKE_LEFT);
		g.food = C(5, 5);
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, 0);
		zassert_equal(snake_head(&g), C(W - 1, 3));
		check_consistent();
	}
	/* self collision still counts in wrap mode */
	{
		uint16_t b[5] = {C(10, 10), C(11, 10), C(12, 10), C(12, 9), C(11, 9)};

		set_body(b, 5, SNAKE_LEFT);
		g.food = C(0, 0);
		snake_turn(&g, SNAKE_DOWN);
		zassert_equal(snake_step(&g) & SNAKE_EV_DIE, SNAKE_EV_DIE);
	}
}

static uint32_t counter;
static uint32_t count_rand(void)
{
	return counter++ * 2654435761u;
}

ZTEST(snake, test_food_never_on_snake)
{
	/* random snakes of every length on a small board, many placements */
	snake_init(&g, 9, 7, 0, NULL, 99);
	for (int n = 1; n < 9 * 7; n++) {
		uint16_t b[63];

		for (int i = 0; i < n; i++) {
			/* serpentine order: a valid snake */
			int y = i / 9, x = (y & 1) ? 8 - i % 9 : i % 9;

			b[i] = C(x, y);
		}
		set_body(b, n, SNAKE_RIGHT);
		for (int k = 0; k < 50; k++) {
			/* every other round a star on the last free cell */
			g.bonus = SNAKE_NONE;
			for (int c = 62; (k & 1) && n < 62 && c >= 0; c--) {
				if (!snake_occupied(&g, (uint16_t)c)) {
					g.bonus = (uint16_t)c;
					break;
				}
			}
			snake_place_food(&g);
			zassert_not_equal(g.food, SNAKE_NONE, "n=%d", n);
			zassert_true(g.food < 63);
			zassert_false(snake_occupied(&g, g.food), "n=%d food %u", n, g.food);
			zassert_not_equal(g.food, g.bonus);
		}
	}
	/* one free cell left: the food goes exactly there */
	{
		uint16_t b[62];

		for (int i = 0; i < 62; i++) {
			int y = i / 9, x = (y & 1) ? 8 - i % 9 : i % 9;

			b[i] = C(x, y);
		}
		set_body(b, 62, SNAKE_RIGHT);
		zassert_equal(g.food, C(8, 6), "the only free cell");
		/* the star takes it: no place for food */
		g.bonus = C(8, 6);
		snake_place_food(&g);
		zassert_equal(g.food, SNAKE_NONE);
	}
	/* every free cell gets picked with the external random source */
	{
		uint8_t hit[63] = {0};

		snake_init(&g, 9, 7, 0, count_rand, 0);
		for (int k = 0; k < 2000; k++) {
			snake_place_food(&g);
			hit[g.food] = 1;
		}
		for (int c = 0; c < 63; c++) {
			zassert_equal(hit[c], !snake_occupied(&g, (uint16_t)c), "cell %d", c);
		}
		zassert_true(counter > 0, "rand32 hook used");
	}
}

ZTEST(snake, test_win)
{
	/* 4x4 board, 15 cells of snake, the food in the last free cell */
	uint16_t b[15];

	snake_init(&g, 4, 4, 0, NULL, 3);
	for (int i = 0; i < 15; i++) {
		int y = i / 4, x = (y & 1) ? 3 - i % 4 : i % 4;

		b[i] = C(x, y);
	}
	set_body(b, 15, SNAKE_LEFT); /* head (1,3) moving left, food at (0,3) */
	zassert_equal(g.food, C(0, 3));
	uint8_t ev = snake_step(&g);

	zassert_equal(ev & (SNAKE_EV_EAT | SNAKE_EV_WIN), SNAKE_EV_EAT | SNAKE_EV_WIN);
	zassert_equal(g.state, SNAKE_WON);
	zassert_equal(g.len + g.grow, 16, "the snake will fill the board");
	zassert_equal(g.food, SNAKE_NONE, "nothing left to eat");
	zassert_equal(snake_step(&g), 0);
	/* Space after the win: a new game */
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	zassert_equal(g.len, SNAKE_START_LEN);
	zassert_equal(g.score, 0);
	zassert_equal(g.high, SNAKE_FOOD_POINTS, "best score kept");
}

ZTEST(snake, test_speed)
{
	int prev = snake_period(0);

	zassert_equal(prev, SNAKE_PERIOD_START);
	zassert_equal(snake_period(SNAKE_FOODS_PER_LEVEL - 1), SNAKE_PERIOD_START);
	zassert_equal(snake_period(SNAKE_FOODS_PER_LEVEL), SNAKE_PERIOD_START - 1);
	for (uint16_t e = 1; e < 1000; e++) {
		int p = snake_period(e);

		zassert_true(p <= prev && p >= SNAKE_PERIOD_MIN, "eaten %u period %d", e, p);
		prev = p;
	}
	zassert_equal(snake_period(1000), SNAKE_PERIOD_MIN);
	zassert_equal(snake_period(0xFFFF), SNAKE_PERIOD_MIN);
	/* ticks: one step every period */
	g.food = C(0, 0);
	snake_space(&g);
	for (int i = 1; i < SNAKE_PERIOD_START; i++) {
		zassert_equal(snake_tick(&g), 0, "tick %d", i);
	}
	zassert_equal(snake_tick(&g) & SNAKE_EV_STEP, SNAKE_EV_STEP);
	zassert_equal(g.steps, 1);
	g.eaten = 100;
	for (int i = 1; i < SNAKE_PERIOD_MIN; i++) {
		zassert_equal(snake_tick(&g), 0);
	}
	zassert_equal(snake_tick(&g) & SNAKE_EV_STEP, SNAKE_EV_STEP);
	/* paused: no ticks count */
	snake_toggle_pause(&g);
	for (int i = 0; i < 50; i++) {
		zassert_equal(snake_tick(&g), 0);
	}
	zassert_equal(g.steps, 2);
}

ZTEST(snake, test_states)
{
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PAUSED);
	zassert_false(snake_turn(&g, SNAKE_UP), "no turns while paused");
	zassert_equal(snake_step(&g), 0);
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	snake_toggle_pause(&g);
	zassert_equal(g.state, SNAKE_PAUSED);
	snake_toggle_pause(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	/* crash, then Space: new game, best score kept */
	g.score = 70;
	g.high = 70;
	g.food = C(0, 0);
	while (g.state == SNAKE_PLAY) {
		snake_step(&g);
	}
	zassert_equal(g.state, SNAKE_OVER);
	snake_toggle_pause(&g);
	zassert_equal(g.state, SNAKE_OVER, "P does nothing after the crash");
	snake_space(&g);
	zassert_equal(g.state, SNAKE_PLAY);
	zassert_equal(g.score, 0);
	zassert_equal(g.high, 70);
	zassert_equal(g.len, SNAKE_START_LEN);
	zassert_equal(g.steps, 0);
	check_consistent();
}

ZTEST(snake, test_bonus)
{
	int expired = 0, got = 0;

	snake_space(&g);
	/* eat SNAKE_BONUS_EVERY foods placed in front of the head */
	for (int i = 0; i < SNAKE_BONUS_EVERY; i++) {
		g.food = snake_head(&g) + 1;
		zassert_equal(snake_step(&g) & SNAKE_EV_EAT, SNAKE_EV_EAT);
		zassert_true(i == SNAKE_BONUS_EVERY - 1 || g.bonus == SNAKE_NONE);
		if (HX() > W - 10) {
			snake_turn(&g, SNAKE_DOWN);
			snake_step(&g);
			snake_turn(&g, SNAKE_LEFT);
		}
	}
	zassert_not_equal(g.bonus, SNAKE_NONE, "star after the 5th food");
	zassert_equal(g.bonus_left, SNAKE_BONUS_STEPS);
	check_consistent();
	/* it expires after SNAKE_BONUS_STEPS steps (the snake keeps off its cell) */
	{
		uint16_t b[3] = {C(0, 0), C(1, 0), C(2, 0)};

		set_body(b, 3, SNAKE_RIGHT);
		g.bonus = C(30, 20);
		g.bonus_left = SNAKE_BONUS_STEPS;
		g.food = C(0, 30);
		for (int i = 0; i < SNAKE_BONUS_STEPS; i++) {
			uint8_t ev;

			if (HX() == W - 2) {
				snake_turn(&g, SNAKE_DOWN);
			}
			ev = snake_step(&g);
			zassert_equal(ev & SNAKE_EV_DIE, 0);
			expired += (ev & SNAKE_EV_EXPIRE) != 0;
			zassert_true(i == SNAKE_BONUS_STEPS - 1 || g.bonus != SNAKE_NONE, "step %d", i);
		}
		zassert_equal(expired, 1);
		zassert_equal(g.bonus, SNAKE_NONE);
		zassert_equal(g.dir, SNAKE_DOWN);
	}
	/* eaten: +SNAKE_BONUS_POINTS and one cell longer */
	g.score = 0;
	g.bonus = snake_head(&g) + W; /* right below the head */
	g.bonus_left = 10;
	{
		uint16_t len = g.len;
		uint8_t ev = snake_step(&g);

		got = (ev & SNAKE_EV_BONUS) != 0;
		zassert_true(got);
		zassert_equal(g.score, SNAKE_BONUS_POINTS);
		zassert_equal(g.bonus, SNAKE_NONE);
		snake_step(&g);
		zassert_equal(g.len, len + 1);
		check_consistent();
	}
}

ZTEST(snake, test_autopilot)
{
	/* the autopilot eats and lives for a long time on boards of several sizes */
	static const uint8_t sizes[][2] = {{W, H}, {20, 15}, {10, 8}};

	for (int s = 0; s < 3; s++) {
		for (uint32_t seed = 1; seed <= 5; seed++) {
			snake_init(&g, sizes[s][0], sizes[s][1], SNAKE_F_AUTO, NULL, seed);
			snake_space(&g);
			for (int i = 0; i < 3000 && g.state == SNAKE_PLAY; i++) {
				uint8_t d = g.dir;

				snake_step(&g);
				zassert_not_equal(g.dir, SNAKE_OPPOSITE(d), "never reverses");
			}
			zassert_true(g.eaten >= 10, "size %d seed %u: %u eaten, state %d", s, seed,
				     g.eaten, g.state);
			check_consistent();
		}
	}
	/* wall ahead: turns away */
	{
		uint16_t b[3] = {C(W - 3, 5), C(W - 2, 5), C(W - 1, 5)};

		snake_init(&g, W, H, 0, NULL, 1);
		set_body(b, 3, SNAKE_RIGHT);
		zassert_not_equal(snake_autopilot(&g), SNAKE_RIGHT);
	}
	/* keys take over: a queued turn wins over the autopilot */
	snake_init(&g, W, H, SNAKE_F_AUTO, NULL, 1);
	g.food = C(W - 1, H / 2);
	snake_space(&g);
	snake_turn(&g, SNAKE_UP);
	snake_step(&g);
	zassert_equal(g.dir, SNAKE_UP);
}

ZTEST(snake, test_ram)
{
	/* the whole game fits a small static block (body ring + bitmap) */
	zassert_true(sizeof(struct snake) <= 2 * SNAKE_MAX_CELLS + SNAKE_MAX_CELLS / 8 + 64,
		     "%u bytes", (unsigned int)sizeof(struct snake));
	TC_PRINT("sizeof(struct snake) = %u\n", (unsigned int)sizeof(struct snake));
}
