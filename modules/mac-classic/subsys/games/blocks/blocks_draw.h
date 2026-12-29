/*
 * zblocks drawing: direct 1-bit frame buffer access (512x342, MSB = left
 * pixel, black = 1). Only cells that changed are drawn each frame.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BLOCKS_DRAW_H_
#define BLOCKS_DRAW_H_

#include <stdint.h>
#include <mac/blocks.h>

/* ---- screen layout (pixels) ---- */
#define BD_CELL    16
#define BD_WELL_X  176                       /* byte 22: cells are 16-bit aligned */
#define BD_WELL_Y  11
#define BD_WELL_X1 (BD_WELL_X + BLK_W * BD_CELL) /* 336 */
#define BD_WELL_Y1 (BD_WELL_Y + BLK_H * BD_CELL) /* 331 */
#define BD_FRAME   4                         /* frame width left/right/below */

/* preview boxes (4 x 2 cells) for the next piece and the hold slot */
#define BD_BOX_X      376
#define BD_NEXT_Y     40
#define BD_HOLD_Y     110
#define BD_BOX_W      (4 * BD_CELL)
#define BD_BOX_H      (2 * BD_CELL)

/* ---- cell patterns ---- */
enum {
	BD_PAT_EMPTY = 0,  /* 1..7: the piece kinds */
	BD_PAT_DEAD = 8,   /* the stack after game over */
	BD_PAT_GHOST = 9,  /* landing place of the falling piece */
	BD_PAT_FLASH = 10, /* full rows before they go */
	BD_PATS
};

/* [pattern][row], 16 pixels per row (exported for the emulator test) */
extern uint16_t zblocks_pat[BD_PATS][BD_CELL];

/* Build the patterns (once). */
void bd_init(void);

/* Clear the screen; draw the frame, the title and the preview frames. */
void bd_screen(void);

/* Draw well cell (col, row) with a pattern. */
void bd_cell(int col, int row, uint8_t pat);

/* Draw a piece kind (0 = none) into the preview box at y. */
void bd_preview(int y, uint8_t kind);

#endif /* BLOCKS_DRAW_H_ */
