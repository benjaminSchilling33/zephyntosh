/*
 * zpong: two-player Pong on the compact Mac screen, the ball is a Zephyr
 * kite. This header is the portable game logic (subsys/games/pong/
 * pong_core.c): no OS calls, no drawing, unit-tested on native_sim.
 *
 * Coordinates are screen pixels (512x342, y down). Positions and speeds of
 * the kite are 24.8 fixed point (PONG_FP); paddles move in whole pixels.
 * One pong_step() is one frame (CONFIG_MAC_PONG_FPS, 30 by default).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_PONG_H_
#define MAC_PONG_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- geometry (pixels) ---- */
#define PONG_W          512
#define PONG_H          342
#define PONG_TOP        40   /* first row of the playing field */
#define PONG_BOTTOM     338  /* first row below the playing field */
#define PONG_WALL_H     2    /* walls at [TOP-3, TOP-1) and [BOTTOM+1, BOTTOM+3) */

#define PONG_PADDLE_W   8    /* one frame-buffer byte */
#define PONG_PADDLE_H   40
#define PONG_PADDLE_X0  16   /* left paddle, byte aligned */
#define PONG_PADDLE_X1  488  /* right paddle, byte aligned */
#define PONG_PADDLE_SPEED 6  /* pixels per frame while a key is held */

#define PONG_KITE_W     16   /* collision box = sprite size */
#define PONG_KITE_H     16
#define PONG_SERVE_OFFSET 24 /* kite waits this far from the middle, away from the receiver */

/* ---- fixed point ---- */
#define PONG_FP_SHIFT   8
#define PONG_FP(x)      ((int32_t)(x) * (1 << PONG_FP_SHIFT))
#define PONG_INT(x)     ((int32_t)(x) >> PONG_FP_SHIFT) /* floor */

/* ---- speeds (fixed point pixels per frame) ---- */
#define PONG_SPEED_START  PONG_FP(5)
#define PONG_SPEED_STEP   (PONG_FP(1) / 4)   /* added on every paddle hit */
#define PONG_SPEED_MAX    PONG_FP(13)
#define PONG_SERVE_VY_MAX PONG_FP(2)         /* random vertical serve speed */

#define PONG_WIN_SCORE  11

/* ---- input bits for pong_step() ---- */
#define PONG_IN_P1_UP   0x01
#define PONG_IN_P1_DOWN 0x02
#define PONG_IN_P2_UP   0x04
#define PONG_IN_P2_DOWN 0x08

/* ---- events returned by pong_step() ---- */
#define PONG_EV_WALL    0x01  /* bounced off the top or bottom wall */
#define PONG_EV_PADDLE  0x02  /* hit a paddle */
#define PONG_EV_POINT   0x04  /* a point was scored (see last_scorer) */
#define PONG_EV_WIN     0x08  /* ... and it won the match (see winner) */

enum pong_state {
	PONG_READY,   /* kite in the middle, waiting for Space to serve */
	PONG_PLAY,
	PONG_PAUSED,
	PONG_OVER,    /* someone reached PONG_WIN_SCORE; Space starts a new match */
};

struct pong {
	int32_t kx, ky;        /* kite top-left, fixed point */
	int32_t vx, vy;        /* fixed point pixels per frame */
	int32_t speed;         /* horizontal speed magnitude */
	int16_t py[2];         /* paddle top rows: [0] left (P1), [1] right (P2) */
	uint8_t score[2];
	uint8_t state;         /* enum pong_state */
	int8_t serve_dir;      /* +1: next serve goes right (to P2), -1: left */
	int8_t last_scorer;    /* 0/1, -1 = none yet */
	int8_t winner;         /* 0/1 when state == PONG_OVER, else -1 */
	uint16_t rally;        /* paddle hits in the current rally */
	uint32_t rng;          /* xorshift32 state, never 0 */
	uint32_t frames;       /* pong_step() calls while playing */
};

/* New match: scores 0, kite in the middle, READY. seed 0 is replaced. */
void pong_init(struct pong *g, uint32_t seed);

/* Kite back to the middle (beside the net, see PONG_SERVE_OFFSET), READY, scores kept. */
void pong_center(struct pong *g);

/* READY -> PLAY: launch the kite in serve_dir with a random vertical speed. */
void pong_serve(struct pong *g);

/*
 * Space: READY -> serve, PLAY -> pause, PAUSED -> resume,
 * OVER -> new match (READY).
 */
void pong_space(struct pong *g);

/* P: PLAY <-> PAUSED (no effect in other states). */
void pong_toggle_pause(struct pong *g);

/* Move the paddles by the held keys (any state except OVER/PAUSED). */
void pong_move_paddles(struct pong *g, uint8_t in);

/*
 * One frame: move the paddles, then (in PLAY) the kite with wall/paddle
 * bounces and scoring. Returns PONG_EV_* bits.
 */
uint8_t pong_step(struct pong *g, uint8_t in);

/* Kite top-left in whole pixels (for drawing). */
static inline int pong_kite_x(const struct pong *g)
{
	return (int)PONG_INT(g->kx);
}

static inline int pong_kite_y(const struct pong *g)
{
	return (int)PONG_INT(g->ky);
}

/*
 * Vertical speed after a paddle hit: offset = kite centre - paddle centre
 * in pixels, range +-(PONG_PADDLE_H + PONG_KITE_H) / 2. Centre hits go
 * almost straight, edge hits up to 3/4 of the horizontal speed.
 */
int32_t pong_bounce_vy(int offset, int32_t speed);

/*
 * Computer player for `zpong demo`: PONG_IN_* bits for `player` (0/1) that
 * move its paddle towards the kite while it approaches, else to the middle.
 */
uint8_t pong_autopilot(const struct pong *g, int player);

#ifdef __cplusplus
}
#endif

#endif /* MAC_PONG_H_ */
