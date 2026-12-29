/*
 * Unit tests of the zpong game logic (<mac/pong.h>): serve, paddles, wall
 * and paddle bounces (incl. no tunnelling at top speed), speed-up, scoring,
 * match end, pause, autopilot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <zephyr/ztest.h>
#include <mac/pong.h>

#define FIELD_H (PONG_BOTTOM - PONG_TOP)
/* kite before the serve: beside the net, away from the receiver */
#define KITE_READY_X(dir) ((PONG_W - PONG_KITE_W) / 2 - (dir) * PONG_SERVE_OFFSET)

static struct pong g;

static void before(void *f)
{
	ARG_UNUSED(f);
	pong_init(&g, 12345);
}

ZTEST_SUITE(pong, NULL, NULL, before, NULL, NULL);

/* Place the kite (pixels) with a velocity (fixed point) and play. */
static void put(int x, int y, int32_t vx, int32_t vy)
{
	g.state = PONG_PLAY;
	g.kx = PONG_FP(x);
	g.ky = PONG_FP(y);
	g.vx = vx;
	g.vy = vy;
	g.speed = abs(vx);
}

ZTEST(pong, test_init)
{
	zassert_equal(g.state, PONG_READY);
	zassert_equal(g.score[0], 0);
	zassert_equal(g.score[1], 0);
	zassert_equal(pong_kite_x(&g), KITE_READY_X(g.serve_dir));
	zassert_equal(pong_kite_y(&g), PONG_TOP + (FIELD_H - PONG_KITE_H) / 2);
	zassert_equal(g.py[0], g.py[1]);
	zassert_equal(g.py[0], PONG_TOP + (FIELD_H - PONG_PADDLE_H) / 2);
	zassert_true(g.serve_dir == 1 || g.serve_dir == -1);
	zassert_equal(g.winner, -1);
	/* nothing moves before the serve */
	zassert_equal(pong_step(&g, 0), 0);
	zassert_equal(pong_kite_x(&g), KITE_READY_X(g.serve_dir));
	pong_init(&g, 0); /* seed 0 must not break xorshift */
	zassert_not_equal(g.rng, 0);
}

ZTEST(pong, test_serve)
{
	for (uint32_t seed = 1; seed < 200; seed++) {
		pong_init(&g, seed);
		int8_t dir = g.serve_dir;

		pong_space(&g);
		zassert_equal(g.state, PONG_PLAY);
		zassert_equal(g.vx, dir > 0 ? PONG_SPEED_START : -PONG_SPEED_START);
		zassert_true(g.vy >= -PONG_SERVE_VY_MAX && g.vy <= PONG_SERVE_VY_MAX, "vy %d", g.vy);
		int x0 = pong_kite_x(&g);

		pong_step(&g, 0);
		zassert_equal(pong_kite_x(&g) - x0, dir * PONG_INT(PONG_SPEED_START));
	}
	/* serve only from READY */
	put(100, 100, PONG_FP(3), 0);
	pong_serve(&g);
	zassert_equal(g.vx, PONG_FP(3));
}

ZTEST(pong, test_paddles)
{
	int16_t y0 = g.py[0];

	pong_step(&g, PONG_IN_P1_UP | PONG_IN_P2_DOWN);
	zassert_equal(g.py[0], y0 - PONG_PADDLE_SPEED);
	zassert_equal(g.py[1], y0 + PONG_PADDLE_SPEED);
	/* both keys of one player cancel */
	pong_step(&g, PONG_IN_P1_UP | PONG_IN_P1_DOWN);
	zassert_equal(g.py[0], y0 - PONG_PADDLE_SPEED);
	/* clamped to the field */
	for (int i = 0; i < 100; i++) {
		pong_step(&g, PONG_IN_P1_UP | PONG_IN_P2_DOWN);
	}
	zassert_equal(g.py[0], PONG_TOP);
	zassert_equal(g.py[1], PONG_BOTTOM - PONG_PADDLE_H);
	/* frozen while paused */
	put(200, 200, PONG_FP(5), 0);
	pong_toggle_pause(&g);
	pong_step(&g, PONG_IN_P1_DOWN);
	zassert_equal(g.py[0], PONG_TOP);
}

ZTEST(pong, test_walls)
{
	/* 3 px above the top wall after the step: reflected 3 px below it */
	put(200, PONG_TOP + 2, 0, PONG_FP(-5));
	zassert_equal(pong_step(&g, 0) & PONG_EV_WALL, PONG_EV_WALL);
	zassert_equal(pong_kite_y(&g), PONG_TOP + 3);
	zassert_equal(g.vy, PONG_FP(5));

	put(200, PONG_BOTTOM - PONG_KITE_H - 1, 0, PONG_FP(4));
	zassert_equal(pong_step(&g, 0) & PONG_EV_WALL, PONG_EV_WALL);
	zassert_equal(pong_kite_y(&g), PONG_BOTTOM - PONG_KITE_H - 3);
	zassert_equal(g.vy, PONG_FP(-4));

	/* long flight: never leaves the field */
	put(100, 100, PONG_FP(1) / 4, PONG_FP(9));
	for (int i = 0; i < 500; i++) {
		pong_step(&g, 0);
		zassert_true(pong_kite_y(&g) >= PONG_TOP &&
			     pong_kite_y(&g) + PONG_KITE_H <= PONG_BOTTOM, "y %d", pong_kite_y(&g));
	}
}

ZTEST(pong, test_paddle_hit_left)
{
	int face = PONG_PADDLE_X0 + PONG_PADDLE_W;

	g.py[0] = 150;
	/* centre hit: kite centre = paddle centre */
	put(face + 2, 150 + PONG_PADDLE_H / 2 - PONG_KITE_H / 2, -PONG_SPEED_START, 0);
	uint8_t ev = pong_step(&g, 0);

	zassert_equal(ev & PONG_EV_PADDLE, PONG_EV_PADDLE);
	zassert_equal(g.vx, PONG_SPEED_START + PONG_SPEED_STEP, "speeds up");
	zassert_equal(g.vy, 0, "centre hit goes straight");
	zassert_equal(pong_kite_x(&g), face + 3, "reflected at the face");
	zassert_equal(g.rally, 1);
}

ZTEST(pong, test_paddle_angle)
{
	int face = PONG_PADDLE_X1 - PONG_KITE_W;

	g.py[1] = 150;
	/* top edge of the right paddle: kite goes up and back left */
	put(face - 2, 150 - PONG_KITE_H + 1, PONG_SPEED_START, 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, PONG_EV_PADDLE);
	zassert_true(g.vx < 0);
	zassert_true(g.vy < 0, "edge hit goes up: %d", g.vy);
	/* lower half: down */
	g.py[1] = 150;
	put(face - 2, 150 + PONG_PADDLE_H - 4, PONG_SPEED_START, 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, PONG_EV_PADDLE);
	zassert_true(g.vy > 0);
	/* bounce angle is symmetric and limited to 3/4 of the speed */
	zassert_equal(pong_bounce_vy(10, PONG_FP(8)), -pong_bounce_vy(-10, PONG_FP(8)));
	zassert_equal(pong_bounce_vy(1000, PONG_FP(8)), PONG_FP(6));
	zassert_equal(pong_bounce_vy(0, PONG_FP(8)), 0);
}

ZTEST(pong, test_miss_and_no_tunnel)
{
	int face = PONG_PADDLE_X0 + PONG_PADDLE_W;

	/* kite just below the paddle: no hit */
	g.py[0] = 100;
	put(face + 2, 100 + PONG_PADDLE_H, -PONG_SPEED_START, 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, 0);
	/* one pixel of overlap is a hit */
	put(face + 2, 100 + PONG_PADDLE_H - 1, -PONG_SPEED_START, 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, PONG_EV_PADDLE);
	/* top speed, kite would jump over the whole paddle in one frame */
	put(face + 1, 110, -PONG_SPEED_MAX, 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, PONG_EV_PADDLE);
	zassert_true(g.vx > 0);
	/* behind the face plane already: out of play, no hit from behind */
	put(face - 4, 110, PONG_FP(2), 0);
	zassert_equal(pong_step(&g, 0) & PONG_EV_PADDLE, 0);
}

ZTEST(pong, test_speed_cap)
{
	int face = PONG_PADDLE_X0 + PONG_PADDLE_W;

	for (int i = 0; i < 100; i++) {
		g.py[0] = 150;
		put(face + 1, 160, -(g.speed ? g.speed : PONG_SPEED_START), 0);
		pong_step(&g, 0);
	}
	zassert_equal(g.speed, PONG_SPEED_MAX);
	zassert_equal(g.vx, PONG_SPEED_MAX);
}

ZTEST(pong, test_point_and_serve_direction)
{
	g.py[0] = PONG_TOP; /* left paddle out of the way */
	put(40, 250, -PONG_FP(5), 0);
	uint8_t ev = 0;

	for (int i = 0; i < 20 && !(ev & PONG_EV_POINT); i++) {
		ev = pong_step(&g, 0);
	}
	zassert_equal(ev & PONG_EV_POINT, PONG_EV_POINT);
	zassert_equal(g.score[1], 1, "right player scores");
	zassert_equal(g.score[0], 0);
	zassert_equal(g.last_scorer, 1);
	zassert_equal(g.state, PONG_READY, "wait for the serve");
	zassert_equal(g.serve_dir, -1, "serve goes to the player who lost the point");
	zassert_equal(pong_kite_x(&g), KITE_READY_X(-1), "kite back in the middle, right of the net");
	zassert_equal(g.speed, PONG_SPEED_START);
	pong_space(&g);
	zassert_true(g.vx < 0);

	/* the other side */
	g.py[1] = PONG_TOP;
	put(PONG_W - 3, 250, PONG_FP(5), 0);
	ev = pong_step(&g, 0);
	zassert_equal(ev & PONG_EV_POINT, PONG_EV_POINT);
	zassert_equal(g.score[0], 1);
	zassert_equal(g.serve_dir, 1);
}

ZTEST(pong, test_match_end)
{
	g.score[0] = PONG_WIN_SCORE - 1;
	g.score[1] = 7;
	g.py[1] = PONG_TOP;
	put(PONG_W - 3, 250, PONG_FP(5), 0);
	uint8_t ev = pong_step(&g, 0);

	zassert_equal(ev & (PONG_EV_POINT | PONG_EV_WIN), PONG_EV_POINT | PONG_EV_WIN);
	zassert_equal(g.state, PONG_OVER);
	zassert_equal(g.winner, 0);
	zassert_equal(g.score[0], PONG_WIN_SCORE);
	/* paddles frozen, Space starts a new match */
	int16_t py = g.py[0];

	pong_step(&g, PONG_IN_P1_DOWN);
	zassert_equal(g.py[0], py);
	pong_space(&g);
	zassert_equal(g.state, PONG_READY);
	zassert_equal(g.score[0], 0);
	zassert_equal(g.score[1], 0);
	zassert_equal(g.winner, -1);
	zassert_equal(g.serve_dir, 1, "loser (right) receives the first serve");
	zassert_equal(pong_kite_x(&g), KITE_READY_X(1));
}

ZTEST(pong, test_pause)
{
	pong_space(&g); /* serve */
	pong_step(&g, 0);
	int32_t x = g.kx;

	pong_toggle_pause(&g);
	zassert_equal(g.state, PONG_PAUSED);
	for (int i = 0; i < 10; i++) {
		zassert_equal(pong_step(&g, 0), 0);
	}
	zassert_equal(g.kx, x, "kite frozen");
	pong_space(&g); /* Space resumes too */
	zassert_equal(g.state, PONG_PLAY);
	pong_space(&g); /* ... and pauses */
	zassert_equal(g.state, PONG_PAUSED);
	pong_toggle_pause(&g);
	pong_step(&g, 0);
	zassert_not_equal(g.kx, x);
	/* P does nothing before the serve */
	pong_init(&g, 3);
	pong_toggle_pause(&g);
	zassert_equal(g.state, PONG_READY);
}

ZTEST(pong, test_autopilot)
{
	/* computer vs computer: rallies happen, and points too, all in the field */
	uint32_t hits = 0, points = 0;

	pong_space(&g);
	for (int i = 0; i < 30 * 600 && g.state != PONG_OVER; i++) {
		uint8_t ev = pong_step(&g, pong_autopilot(&g, 0) | pong_autopilot(&g, 1));

		hits += (ev & PONG_EV_PADDLE) != 0;
		if (ev & PONG_EV_POINT) {
			points++;
			pong_space(&g);
		}
		zassert_true(g.py[0] >= PONG_TOP && g.py[0] + PONG_PADDLE_H <= PONG_BOTTOM);
	}
	zassert_true(hits > 20, "hits %u", hits);
	zassert_true(points > 0, "points %u", points);
	TC_PRINT("autopilot: %u hits, %u points, score %u:%u\n", hits, points, g.score[0],
		 g.score[1]);
}
