#include <string.h>
#include <mac/mactext.h>
#include "fake_mactext.h"

struct fake_mactext fm;

void fm_reset(void)
{
	memset(&fm, 0, sizeof(fm));
	memset(fm.cell, '?', sizeof(fm.cell)); /* "unknown" screen content */
	fm.rule_row = -1;
	fm.console_attached = true; /* driver default: printk on screen */
}

const char *fm_row(int r)
{
	static char b[FM_COLS + 1];
	int n = FM_COLS;

	memcpy(b, fm.cell[r], FM_COLS);
	while (n > 0 && b[n - 1] == ' ') {
		n--;
	}
	b[n] = 0;
	return b;
}

void mt_put_cell(int row, int col, char c, uint8_t attr)
{
	if (row < 0 || row >= FM_ROWS || col < 0 || col >= FM_COLS) {
		return;
	}
	fm.cell[row][col] = c;
	fm.inv[row][col] = attr & MT_ATTR_INVERSE;
	fm.glyphs++;
}

/* n characters from (row, col), clipped at the right edge (mactext.h) */
void mt_put_run(int row, int col, const char *s, int n, uint8_t attr)
{
	for (int i = 0; i < n; i++) {
		mt_put_cell(row, col + i, s[i], attr);
	}
}

void mt_clear_eol(int row, int col)
{
	for (int c = col; c < FM_COLS; c++) {
		fm.cell[row][c] = ' ';
		fm.inv[row][c] = false;
	}
}

void mt_scroll(int top, int bottom, int n)
{
	int h = bottom - top + 1;

	fm.scrolls++;
	if (n > 0) {
		memmove(fm.cell[top], fm.cell[top + n], (size_t)(h - n) * FM_COLS);
		memmove(fm.inv[top], fm.inv[top + n], (size_t)(h - n) * FM_COLS);
		memset(fm.cell[bottom - n + 1], ' ', (size_t)n * FM_COLS);
		memset(fm.inv[bottom - n + 1], 0, (size_t)n * FM_COLS);
	} else {
		n = -n;
		memmove(fm.cell[top + n], fm.cell[top], (size_t)(h - n) * FM_COLS);
		memmove(fm.inv[top + n], fm.inv[top], (size_t)(h - n) * FM_COLS);
		memset(fm.cell[top], ' ', (size_t)n * FM_COLS);
		memset(fm.inv[top], 0, (size_t)n * FM_COLS);
	}
}

void mt_goto(int row, int col)
{
	fm.cur_row = row;
	fm.cur_col = col;
}

void mt_cursor_show(bool show)
{
	fm.cur_vis = show;
}

void mt_draw_hline(int y, int x0, int x1)
{
	(void)x0;
	(void)x1;
	fm.rule_row = (y - 1) / MT_CELL_H; /* 1-pixel top margin */
}

void mt_bell(void)
{
	fm.bells++;
}

void mt_console_attach(bool attach)
{
	fm.console_attached = attach;
}
