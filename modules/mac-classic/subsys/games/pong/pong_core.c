/*
 * zpong game logic: paddles, kite physics (fixed point), bounces, scoring,
 * serve/pause/game-over states. Portable C, no OS calls (<mac/pong.h>).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <mac/pong.h>

#define FIELD_H     (PONG_BOTTOM - PONG_TOP)
#define PADDLE_MIN  PONG_TOP
#define PADDLE_MAX  (PONG_BOTTOM - PONG_PADDLE_H)
#define KITE_X0     ((PONG_W - PONG_KITE_W) / 2)
#define KITE_Y0     (PONG_TOP + (FIELD_H - PONG_KITE_H) / 2)

/* Paddle faces the kite bounces off (x of the kite's left edge on contact) */
#define FACE_L      (PONG_PADDLE_X0 + PONG_PADDLE_W)           /* kite left edge */
#define FACE_R      (PONG_PADDLE_X1 - PONG_KITE_W)             /* kite left edge */

static uint32_t rnd(struct pong *g)
{
	uint32_t x = g->rng;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	g->rng = x;
	return x;
}

void pong_center(struct pong *g)
{
	/* beside the net, on the side away from the receiver */
	g->kx = PONG_FP(KITE_X0 - g->serve_dir * PONG_SERVE_OFFSET);
	g->ky = PONG_FP(KITE_Y0);
	g->vx = 0;
	g->vy = 0;
	g->speed = PONG_SPEED_START;
	g->rally = 0;
	g->state = PONG_READY;
}

void pong_init(struct pong *g, uint32_t seed)
{
	g->rng = seed ? seed : 0x2545F491u;
	g->score[0] = 0;
	g->score[1] = 0;
	g->py[0] = (int16_t)(PONG_TOP + (FIELD_H - PONG_PADDLE_H) / 2);
	g->py[1] = g->py[0];
	g->serve_dir = (rnd(g) & 1) ? 1 : -1;
	g->last_scorer = -1;
	g->winner = -1;
	g->frames = 0;
	pong_center(g);
}

void pong_serve(struct pong *g)
{
	if (g->state != PONG_READY) {
		return;
	}
	g->speed = PONG_SPEED_START;
	g->vx = g->serve_dir > 0 ? g->speed : -g->speed;
	/* -SERVE_VY_MAX .. +SERVE_VY_MAX in 1/8 pixel steps */
	g->vy = (int32_t)(rnd(g) % (2u * (PONG_SERVE_VY_MAX / 32) + 1u)) * 32 - PONG_SERVE_VY_MAX;
	g->rally = 0;
	g->state = PONG_PLAY;
}

void pong_space(struct pong *g)
{
	switch (g->state) {
	case PONG_READY:
		pong_serve(g);
		break;
	case PONG_PLAY:
		g->state = PONG_PAUSED;
		break;
	case PONG_PAUSED:
		g->state = PONG_PLAY;
		break;
	case PONG_OVER:
	default: {
		uint32_t seed = g->rng;
		int8_t loser = (int8_t)(g->winner == 0 ? 1 : 0);

		pong_init(g, seed);
		/* the loser of the last match receives the first serve's kite */
		g->serve_dir = loser == 0 ? -1 : 1;
		pong_center(g);
		break;
	}
	}
}

void pong_toggle_pause(struct pong *g)
{
	if (g->state == PONG_PLAY) {
		g->state = PONG_PAUSED;
	} else if (g->state == PONG_PAUSED) {
		g->state = PONG_PLAY;
	}
}

static int16_t clamp_paddle(int v)
{
	if (v < PADDLE_MIN) {
		v = PADDLE_MIN;
	}
	if (v > PADDLE_MAX) {
		v = PADDLE_MAX;
	}
	return (int16_t)v;
}

void pong_move_paddles(struct pong *g, uint8_t in)
{
	static const uint8_t up[2] = {PONG_IN_P1_UP, PONG_IN_P2_UP};
	static const uint8_t down[2] = {PONG_IN_P1_DOWN, PONG_IN_P2_DOWN};

	if (g->state == PONG_PAUSED || g->state == PONG_OVER) {
		return;
	}
	for (int p = 0; p < 2; p++) {
		int d = 0;

		if (in & up[p]) {
			d -= PONG_PADDLE_SPEED;
		}
		if (in & down[p]) {
			d += PONG_PADDLE_SPEED;
		}
		g->py[p] = clamp_paddle(g->py[p] + d);
	}
}

int32_t pong_bounce_vy(int offset, int32_t speed)
{
	const int half = (PONG_PADDLE_H + PONG_KITE_H) / 2;

	if (offset > half) {
		offset = half;
	}
	if (offset < -half) {
		offset = -half;
	}
	/* vy = speed * 3/4 * offset / half; 32-bit safe: speed < 2^12 */
	return (speed * 3 * offset) / (4 * half);
}

uint8_t pong_autopilot(const struct pong *g, int player)
{
	int target = PONG_TOP + (FIELD_H - PONG_PADDLE_H) / 2;
	int py = g->py[player];
	int kx = PONG_INT(g->kx);
	/* reacts only once the kite has crossed the net towards it */
	bool coming = player == 0 ? g->vx < 0 && kx < PONG_W / 2 - PONG_KITE_W
				  : g->vx > 0 && kx > PONG_W / 2;

	if (g->state == PONG_PLAY && coming) {
		/*
		 * Aim at a different spot of the paddle each rally (sharper
		 * angles), +-(PADDLE_H / 2 + 2): still a hit when the paddle is
		 * there in time, but fast steep kites get past.
		 */
		int aim = (int)((g->rally * 7u + (unsigned int)player * 5u + g->score[0] * 3u +
				 g->score[1]) % 9u) - 4;

		target = PONG_INT(g->ky) + PONG_KITE_H / 2 - PONG_PADDLE_H / 2 +
			 aim * (PONG_PADDLE_H / 2 + 2) / 4;
	}
	/* half the paddle speed: steep, fast kites get past */
	if (g->frames & 1u) {
		return 0;
	}
	if (py < target - PONG_PADDLE_SPEED / 2) {
		return player == 0 ? PONG_IN_P1_DOWN : PONG_IN_P2_DOWN;
	}
	if (py > target + PONG_PADDLE_SPEED / 2) {
		return player == 0 ? PONG_IN_P1_UP : PONG_IN_P2_UP;
	}
	return 0;
}

/* Does the kite at row y (top) overlap the paddle with top py? */
static bool overlaps(int y, int py)
{
	return y + PONG_KITE_H > py && y < py + PONG_PADDLE_H;
}

static void paddle_hit(struct pong *g, int p, int y)
{
	int offset = (y + PONG_KITE_H / 2) - (g->py[p] + PONG_PADDLE_H / 2);

	g->rally++;
	if (g->speed + PONG_SPEED_STEP <= PONG_SPEED_MAX) {
		g->speed += PONG_SPEED_STEP;
	} else {
		g->speed = PONG_SPEED_MAX;
	}
	g->vx = p == 0 ? g->speed : -g->speed;
	g->vy = pong_bounce_vy(offset, g->speed);
}

static uint8_t point(struct pong *g, int scorer)
{
	uint8_t ev = PONG_EV_POINT;

	g->score[scorer]++;
	g->last_scorer = (int8_t)scorer;
	/* the player who lost the point receives the next serve */
	g->serve_dir = scorer == 0 ? 1 : -1;
	pong_center(g);
	if (g->score[scorer] >= PONG_WIN_SCORE) {
		g->winner = (int8_t)scorer;
		g->state = PONG_OVER;
		ev |= PONG_EV_WIN;
	}
	return ev;
}

uint8_t pong_step(struct pong *g, uint8_t in)
{
	uint8_t ev = 0;
	int32_t ox, nx, ny;
	int y;

	pong_move_paddles(g, in);
	if (g->state != PONG_PLAY) {
		return 0;
	}
	g->frames++;

	ox = g->kx;
	nx = g->kx + g->vx;
	ny = g->ky + g->vy;

	/* top / bottom walls: reflect the overshoot */
	if (ny < PONG_FP(PONG_TOP)) {
		ny = 2 * PONG_FP(PONG_TOP) - ny;
		g->vy = -g->vy;
		ev |= PONG_EV_WALL;
	} else if (ny > PONG_FP(PONG_BOTTOM - PONG_KITE_H)) {
		ny = 2 * PONG_FP(PONG_BOTTOM - PONG_KITE_H) - ny;
		g->vy = -g->vy;
		ev |= PONG_EV_WALL;
	}
	y = (int)PONG_INT(ny);

	/*
	 * Paddles: swept test against the face plane, so no speed can tunnel
	 * through. A kite already behind the face plane is out of play.
	 */
	if (g->vx < 0 && ox >= PONG_FP(FACE_L) && nx < PONG_FP(FACE_L) && overlaps(y, g->py[0])) {
		nx = 2 * PONG_FP(FACE_L) - nx;
		paddle_hit(g, 0, y);
		ev |= PONG_EV_PADDLE;
	} else if (g->vx > 0 && ox <= PONG_FP(FACE_R) && nx > PONG_FP(FACE_R) &&
		   overlaps(y, g->py[1])) {
		nx = 2 * PONG_FP(FACE_R) - nx;
		paddle_hit(g, 1, y);
		ev |= PONG_EV_PADDLE;
	}

	g->kx = nx;
	g->ky = ny;

	/* fully off screen: point for the other player */
	if (nx <= PONG_FP(-PONG_KITE_W)) {
		ev |= point(g, 1);
	} else if (nx >= PONG_FP(PONG_W)) {
		ev |= point(g, 0);
	}
	return ev;
}
