/* In-memory implementation of the <mac/mactext.h> subset maccon uses (unit tests). */
#ifndef FAKE_MACTEXT_H_
#define FAKE_MACTEXT_H_
#include <stdbool.h>
#include <stdint.h>

#define FM_COLS 85
#define FM_ROWS 34

struct fake_mactext {
	char cell[FM_ROWS][FM_COLS];
	bool inv[FM_ROWS][FM_COLS];
	int cur_row, cur_col;
	bool cur_vis;
	int rule_row;
	int bells;
	unsigned long glyphs;   /* characters drawn by put/clear (cost model) */
	int scrolls;
	bool console_attached;
};

extern struct fake_mactext fm;
void fm_reset(void);
/* Row text with trailing blanks removed (static buffer). */
const char *fm_row(int r);
#endif
