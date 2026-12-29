/*
 * zsnake drawing: direct 1-bit frame buffer access (512x342, MSB = left
 * pixel, black = 1). A cell is 8x8 pixels = one byte on 8 scanlines, so
 * a step draws only a few bytes (head, neck, tail, food).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SNAKE_DRAW_H_
#define SNAKE_DRAW_H_

#include <stdint.h>
#include <mac/snake.h>

/* Field geometry (pixels): cell (x, y) at (SD_X0 + 8x, SD_Y0 + 8y) */
#define SD_CELL 8
#define SD_X0   8    /* frame-buffer byte 1 */
#define SD_Y0   24
/* 2-pixel border around the field, 1 pixel gap */
#define SD_BORDER_TOP    (SD_Y0 - 3)                        /* rows 21, 22 */
#define SD_BORDER_BOTTOM (SD_Y0 + SNAKE_MAX_H * SD_CELL + 1) /* rows 337, 338 */

enum sd_kind {
	SD_EMPTY,
	SD_BODY,
	SD_FOOD,
	SD_BONUS,
	SD_HEAD,      /* + direction (SD_HEAD + SNAKE_UP ...) */
	SD_DEAD = SD_HEAD + 4, /* + direction */
	SD_KINDS = SD_DEAD + 4,
};

/* Build the sprites from the ASCII art (once). */
void sd_init(void);

/* Clear the screen and draw the border (dashed in wrap mode). */
void sd_field(bool wrap);

/* Clear all cells of the field. */
void sd_clear_cells(void);

/* Draw one cell (kind: enum sd_kind). */
void sd_cell(int x, int y, int kind);

/* The 8 bytes of a sprite (for the cell repair after text). */
const uint8_t *sd_sprite(int kind);

#endif /* SNAKE_DRAW_H_ */
