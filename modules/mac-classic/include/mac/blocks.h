/*
 * zblocks: a falling-block puzzle for the compact Mac screen. This header is
 * the portable game logic (subsys/games/blocks/blocks_core.c): no OS calls,
 * no drawing, unit-tested on native_sim and qemu m68000.
 *
 * The well is BLK_W x BLK_H cells, row 0 at the top. Pieces are four cells
 * in a 4x4 box (one 16-bit mask per rotation, bit 15 = row 0 column 0).
 * Rows above the well (y < 0) are free space: a piece may rotate there,
 * but a piece that locks with a cell above row 0 ends the game.
 *
 * One blk_step() is one frame (CONFIG_MAC_BLOCKS_FPS, 30 by default). The
 * caller passes the keys held now and the keys pressed since the last step;
 * the key repeat for held Left/Right/Down is done here, so it is the same
 * on every machine and testable.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_BLOCKS_H_
#define MAC_BLOCKS_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLK_W 10
#define BLK_H 20

/* Cell values in the board (0 = empty) and piece kinds 1..7 */
enum blk_kind {
	BLK_EMPTY = 0,
	BLK_I, BLK_O, BLK_T, BLK_S, BLK_Z, BLK_J, BLK_L,
	BLK_KINDS = 7,
};

/* ---- timing (frames at 30 fps) ---- */
#define BLK_DAS_DELAY    7   /* held Left/Right: first repeat after 7 frames */
#define BLK_DAS_REPEAT   2   /* ... then one cell every 2 frames */
#define BLK_LOCK_FRAMES  15  /* on the floor this long -> lock */
#define BLK_LOCK_RESETS  10  /* moves/rotations that restart the lock timer */
#define BLK_CLEAR_FRAMES 9   /* full rows flash this long before they go */
#define BLK_LINES_PER_LEVEL 8
#define BLK_MAX_LEVEL    15

/* ---- input bits (held and pressed) ---- */
#define BLK_IN_LEFT  0x01
#define BLK_IN_RIGHT 0x02
#define BLK_IN_DOWN  0x04  /* soft drop */
#define BLK_IN_ROT   0x08  /* rotate clockwise */
#define BLK_IN_ROTL  0x10  /* rotate counter-clockwise */
#define BLK_IN_DROP  0x20  /* hard drop */
#define BLK_IN_HOLD  0x40  /* swap with the hold slot (once per piece) */

/* ---- events returned by blk_step() ---- */
#define BLK_EV_MOVE  0x01  /* the falling piece moved or rotated */
#define BLK_EV_LOCK  0x02  /* a piece locked */
#define BLK_EV_CLEAR 0x04  /* rows are full (see clear_mask, last_lines) */
#define BLK_EV_LEVEL 0x08  /* level went up */
#define BLK_EV_OVER  0x10  /* game over */
#define BLK_EV_SPAWN 0x20  /* a new piece appeared */

enum blk_state {
	BLK_PLAY,
	BLK_CLEARING, /* full rows flash, no falling piece */
	BLK_PAUSED,
	BLK_OVER,
};

typedef uint32_t (*blk_rand_fn)(void);

/*
 * Field order: 32-bit, 16-bit, then 8-bit members, so the 32-bit (m68k)
 * layout has no padding; tests/e2e/snow_blocks.py reads it from memory.
 */
struct blk_game {
	uint32_t clear_mask;         /* bit r = row r is full (BLK_CLEARING) */
	uint32_t score;
	uint32_t frames;             /* blk_step() calls while playing */
	uint32_t version;            /* +1 on every change that needs drawing */
	int32_t ai_best;             /* autopilot: best placement score so far */
	blk_rand_fn rand;
	uint16_t lines;
	uint16_t pieces;             /* pieces spawned */
	uint16_t cleared[4];         /* clears of 1, 2, 3, 4 rows */
	uint16_t ai_piece;           /* autopilot: plan made for this piece number */
	uint8_t board[BLK_H][BLK_W]; /* enum blk_kind */
	uint8_t bag[BLK_KINDS];      /* shuffled kinds still to come */
	uint8_t bag_n;               /* kinds left in bag[] */
	uint8_t cur, rot;            /* falling piece kind (0 = none), rotation 0..3 */
	int8_t px, py;               /* its 4x4 box: column, row (may be < 0) */
	uint8_t next, hold;          /* preview, hold slot (0 = empty) */
	uint8_t hold_used;           /* hold already used for this piece */
	uint8_t state;               /* enum blk_state */
	uint8_t paused_from;         /* state to resume to */
	uint8_t level;               /* 1..BLK_MAX_LEVEL */
	uint8_t fall_cnt;            /* frames since the last gravity row */
	uint8_t lock_cnt;            /* frames on the floor */
	uint8_t lock_resets;
	uint8_t das_dir;             /* BLK_IN_LEFT/RIGHT being repeated, 0 = none */
	uint8_t das_cnt;
	uint8_t anim;                /* BLK_CLEARING frames left */
	uint8_t last_lines;          /* rows of the last clear (1..4) */
	int8_t ai_x;                 /* autopilot target column and rotation */
	uint8_t ai_rot;
	uint8_t ai_stage;            /* autopilot: next search step (rotation * 2 + half) */
};

/* Points for clearing 1..4 rows at once, times the level */
extern const uint16_t blk_clear_points[5];
/* Frames per gravity row for levels 1..BLK_MAX_LEVEL (index level - 1) */
extern const uint8_t blk_gravity[BLK_MAX_LEVEL];
/* Cell masks [kind - 1][rotation]: bit (15 - (row * 4 + col)) */
extern const uint16_t blk_shapes[BLK_KINDS][4];

/* New game: empty well, level 1, first piece falling. */
void blk_init(struct blk_game *g, blk_rand_fn rand);

/*
 * One frame. held: BLK_IN_* keys held now; pressed: keys pressed since the
 * last step (a press shorter than a frame still counts). Returns BLK_EV_*.
 */
uint8_t blk_step(struct blk_game *g, uint8_t held, uint8_t pressed);

/* P: PLAY/CLEARING <-> PAUSED. */
void blk_toggle_pause(struct blk_game *g);

/* Level for a line count (1 + lines / BLK_LINES_PER_LEVEL, capped). */
uint8_t blk_level_for(uint16_t lines);

/* Can piece kind/rot sit with its box at column x, row y? */
bool blk_fits(const struct blk_game *g, uint8_t kind, uint8_t rot, int x, int y);

/* Row the falling piece would land on with a hard drop (its box y). */
int blk_ghost_y(const struct blk_game *g);

/* Draw the next kind from the bag (refilled and shuffled when empty). */
uint8_t blk_bag_draw(struct blk_game *g);

/* Iterate the 4 cells of a mask: returns the count, rows/cols in r[], c[]. */
int blk_cells(uint16_t mask, int8_t r[4], int8_t c[4]);

/*
 * Computer player for `zblocks demo`: picks the best rotation and column
 * for the falling piece and returns the BLK_IN_* press that takes it
 * there, then a hard drop. The search is spread over the first calls for
 * each piece (half the columns of one rotation per call; these return 0) so no single call
 * takes long on a 68000. The answer depends only on the game state, so
 * the caller may ignore some answers to slow the computer down.
 */
uint8_t blk_autopilot(struct blk_game *g);

#ifdef __cplusplus
}
#endif

#endif /* MAC_BLOCKS_H_ */
