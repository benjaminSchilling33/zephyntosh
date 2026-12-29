/*
 * zsnake: snake on the compact Mac screen. This header is the portable game
 * logic (subsys/games/snake/snake_core.c): no OS calls, no drawing,
 * unit-tested on native_sim.
 *
 * The board is a grid of w x h cells (at most SNAKE_MAX_W x SNAKE_MAX_H;
 * the Mac uses the maximum: 62 x 39 cells of 8x8 pixels). A cell index is
 * y * w + x. The snake body is a ring buffer of cell indices (no heap);
 * an occupancy bitmap makes the self-collision test and the food placement
 * cheap.
 *
 * Time is counted in ticks (SNAKE_TICK_HZ, the 120 Hz system tick of the
 * compact Mac). snake_tick() moves the snake one cell every
 * snake_period(eaten) ticks: the snake speeds up as it grows.
 *
 * Twists: wrap mode (SNAKE_F_WRAP: the walls are open, the snake comes back
 * on the other side) and bonus food (a star after every SNAKE_BONUS_EVERY
 * foods that disappears after SNAKE_BONUS_STEPS steps).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_SNAKE_H_
#define MAC_SNAKE_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- board ---- */
#define SNAKE_MAX_W      62
#define SNAKE_MAX_H      39
#define SNAKE_MAX_CELLS  (SNAKE_MAX_W * SNAKE_MAX_H)  /* 2418 */
#define SNAKE_NONE       0xFFFFu                      /* no cell */
#define SNAKE_START_LEN  4

/* ---- speed: ticks per step ---- */
#define SNAKE_TICK_HZ       120
#define SNAKE_PERIOD_START  12  /* 10 steps/s */
#define SNAKE_PERIOD_MIN    4   /* 30 steps/s */
#define SNAKE_FOODS_PER_LEVEL 4 /* one tick faster every 4 foods */

/* ---- food ---- */
#define SNAKE_FOOD_POINTS   10
#define SNAKE_BONUS_POINTS  50
#define SNAKE_BONUS_EVERY   5   /* a bonus star appears after every 5th food */
#define SNAKE_BONUS_STEPS   60  /* ... and disappears after 60 steps */
#define SNAKE_BONUS_BLINK   20  /* it blinks during its last 20 steps */

/* ---- directions ---- */
enum snake_dir {
	SNAKE_RIGHT,
	SNAKE_DOWN,
	SNAKE_LEFT,
	SNAKE_UP,
};

#define SNAKE_OPPOSITE(d) (((d) + 2) & 3)

/* ---- flags ---- */
#define SNAKE_F_WRAP  0x01  /* open walls: wrap around */
#define SNAKE_F_AUTO  0x02  /* autopilot steers when no turn is queued (zsnake demo) */

/* ---- events returned by snake_step()/snake_tick() ---- */
#define SNAKE_EV_STEP   0x01  /* the snake moved */
#define SNAKE_EV_EAT    0x02  /* ate the food */
#define SNAKE_EV_BONUS  0x04  /* ate the bonus star */
#define SNAKE_EV_DIE    0x08  /* hit a wall or itself: state OVER */
#define SNAKE_EV_WIN    0x10  /* the snake fills the board: state WON */
#define SNAKE_EV_EXPIRE 0x20  /* the bonus star disappeared */

enum snake_state {
	SNAKE_READY,  /* new game, waiting for Space or an arrow key */
	SNAKE_PLAY,
	SNAKE_PAUSED,
	SNAKE_OVER,   /* crashed; Space starts a new game */
	SNAKE_WON,    /* board full; Space starts a new game */
};

#define SNAKE_TURNQ 2  /* queued turns (the current one plus one quick double tap) */

struct snake {
	/* fixed-size part first: read by tests/e2e/snow_snake.py */
	uint8_t w, h;          /* board size in cells */
	uint8_t state;         /* enum snake_state */
	uint8_t flags;         /* SNAKE_F_* */
	uint8_t dir;           /* direction of the last step */
	uint8_t nq;            /* queued turns */
	uint8_t q[SNAKE_TURNQ];
	uint16_t len;          /* cells in the body, head included */
	uint16_t head_i;       /* ring index of the head */
	uint16_t grow;         /* pending growth (cells) */
	uint16_t food;         /* food cell (SNAKE_NONE: board full) */
	uint16_t bonus;        /* bonus star cell or SNAKE_NONE */
	uint16_t bonus_left;   /* steps until the star disappears */
	uint16_t prev_head;    /* last step: the old head cell (now body) */
	uint16_t freed;        /* last step: the tail cell that became empty, or SNAKE_NONE */
	uint16_t eaten;        /* foods eaten this game */
	uint16_t ticks;        /* ticks since the last step */
	uint32_t score;
	uint32_t high;         /* best score of the session (kept by snake_reset) */
	uint32_t steps;        /* steps this game */
	uint32_t rng;          /* xorshift32 state if no rand32 hook */
	uint32_t (*rand32)(void); /* random source (zsnake: sys_rand32_get) */
	uint16_t body[SNAKE_MAX_CELLS];          /* ring buffer of cell indices */
	uint8_t occ[(SNAKE_MAX_CELLS + 7) / 8];  /* occupancy bitmap of the body */
};

/*
 * New session: w x h board (clamped to 4..SNAKE_MAX), flags, high score 0.
 * rand32 NULL: built-in xorshift32 from seed (deterministic, for tests).
 */
void snake_init(struct snake *g, int w, int h, uint8_t flags, uint32_t (*rand32)(void),
		uint32_t seed);

/* New game on the same board, high score kept: snake of SNAKE_START_LEN in the middle, READY. */
void snake_reset(struct snake *g);

/*
 * Arrow key: queue a turn (at most SNAKE_TURNQ). A turn to the direction
 * the snake will already have, or a 180-degree reversal, is ignored.
 * In READY a valid turn starts the game. Returns true if queued.
 */
bool snake_turn(struct snake *g, uint8_t dir);

/* Space: READY -> PLAY, PLAY <-> PAUSED, OVER/WON -> new game in PLAY. */
void snake_space(struct snake *g);

/* P: PLAY <-> PAUSED. */
void snake_toggle_pause(struct snake *g);

/* Ticks per step after `eaten` foods. */
int snake_period(uint16_t eaten);

/* One tick: steps when snake_period() ticks have passed (PLAY only). */
uint8_t snake_tick(struct snake *g);

/* One step now (PLAY only): move, eat, grow, collide. Returns SNAKE_EV_*. */
uint8_t snake_step(struct snake *g);

/* Autopilot direction (greedy towards the star/food, avoids walls, itself and small pockets). */
uint8_t snake_autopilot(const struct snake *g);

/* Put new food on a random free cell (never on the snake or the star). */
void snake_place_food(struct snake *g);

/* Body cells: i = 0 is the head, len - 1 the tail. */
static inline uint16_t snake_cell(const struct snake *g, int i)
{
	int k = (int)g->head_i - i;

	if (k < 0) {
		k += SNAKE_MAX_CELLS;
	}
	return g->body[k];
}

/*
 * Cell -> column x, row y. The 68000 has no 32-bit divide (gcc calls
 * __divsi3/__modsi3): one divu.w gives both quotient and remainder.
 */
static inline void snake_xy(const struct snake *g, uint16_t cell, int *x, int *y)
{
#if defined(__m68k__)
	uint32_t v = cell;

	__asm__("divu.w %1,%0" : "+d"(v) : "d"((uint16_t)g->w) : "cc");
	*y = (int)(v & 0xFFFFu);
	*x = (int)(v >> 16);
#else
	*x = cell % g->w;
	*y = cell / g->w;
#endif
}

static inline uint16_t snake_head(const struct snake *g)
{
	return g->body[g->head_i];
}

static inline bool snake_occupied(const struct snake *g, uint16_t cell)
{
	return (g->occ[cell >> 3] >> (cell & 7)) & 1;
}

#ifdef __cplusplus
}
#endif

#endif /* MAC_SNAKE_H_ */
