/*
 * zpong drawing: direct 1-bit frame buffer access (512x342, MSB = left
 * pixel, black = 1). Only changed regions are touched each frame.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PONG_DRAW_H_
#define PONG_DRAW_H_

#include <stdint.h>
#include <mac/pong.h>

#define PONG_KITE_FRAMES 4  /* 2 tail phases x 2 directions */

/* Build the sprite frames from the ASCII art (once). */
void pd_init(void);

/* Clear the screen and draw walls and net. */
void pd_field(void);

/* XOR the kite (frame 0..PONG_KITE_FRAMES-1) at x, y; clipped left/right. */
void pd_kite_xor(int x, int y, int frame);

/*
 * Move the kite from (ox, oy, frame of) to (nx, ny, nf): both XORs are
 * applied together, one write per byte and scanline, so the beam never
 * shows two kites or none.
 */
void pd_kite_move(int ox, int oy, int of, int nx, int ny, int nf);

/* Draw a paddle at column byte x/8, moving it from old_y to new_y (old_y < 0: none). */
void pd_paddle(int x, int old_y, int new_y);

/* Big score digits for player 0 (left of the net) or 1 (right). */
void pd_score(int player, int value);

/* Redraw net, walls and paddles in rows y0..y1-1 (after text was cleared). */
void pd_repair_rows(int y0, int y1, const int16_t py[2]);

#endif /* PONG_DRAW_H_ */
