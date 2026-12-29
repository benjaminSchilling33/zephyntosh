/*
 * mactext: text console on the compact Macintosh 512x342 1-bit screen.
 *
 * 6x10 cells -> 85 x 34 characters, 1 pixel left/top margin
 * (docs/design.md "Text console").
 * Frame buffer: bit 7 of each byte is the leftmost pixel, 1 = black,
 * 64 bytes per scan line.
 *
 * Speed (68000, no cache, every RAM access shared with the video circuit):
 *  - All output first goes to the shadow buffer (mactext_chars/attrs) and
 *    marks a dirty column span per row; a flush then draws each dirty span
 *    in one go with the table renderer (mactext_render.c) and moves the
 *    cursor block once, instead of drawing every character and the cursor
 *    twice per character.
 *  - Jump scroll: a newline on the last row of a full-screen scroll region
 *    does not move the frame buffer. The new line goes to a spare shadow row
 *    below the screen ("pending" rows); the flush scrolls the screen once by
 *    all pending lines (movem.l copies). The first scroll after a quiet
 *    period is drawn at once; while output keeps coming, at most every
 *    CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS (a k_work flushes the rest).
 *  - mt_write() flushes at its end, mt_putc() (printk) at each newline,
 *    otherwise a short k_work does. In contexts where that work cannot run
 *    (before the kernel, ISRs, interrupts locked, cooperative threads)
 *    everything is flushed at once.
 * Every other API call first brings the screen up to date, so drawing
 * done directly on the frame buffer (bitmaps, rules, games) stays in order.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/devicetree.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/printk-hooks.h>
#include <zephyr/sys/libc-hooks.h>

#include <mac/mactext.h>

#include "mactext_render.h"

#define FB_NODE   DT_CHOSEN(mac_text_console)
#define FB_BASE   DT_REG_ADDR(FB_NODE)
#define FB_W      DT_PROP(FB_NODE, width)
#define FB_H      DT_PROP(FB_NODE, height)
#define FB_STRIDE DT_PROP(FB_NODE, stride)

#define X0 1 /* left margin in pixels */
#define Y0 1 /* top margin in pixels */

BUILD_ASSERT(X0 == MT_ORIGIN_X && Y0 == MT_ORIGIN_Y, "keep <mac/mactext.h> in sync");
BUILD_ASSERT(X0 + MT_COLS * MT_CELL_W <= FB_W, "grid wider than the screen");
BUILD_ASSERT(Y0 + MT_ROWS * MT_CELL_H <= FB_H, "grid taller than the screen");
BUILD_ASSERT((FB_BASE % 4) == 0 && (FB_STRIDE % 4) == 0, "frame buffer must be long aligned");
BUILD_ASSERT(FB_STRIDE == MTR_STRIDE, "renderer assumes 64-byte scan lines");
BUILD_ASSERT((MT_CELL_H * FB_STRIDE) % 40 == 0, "row copies are done 40 bytes at a time");

extern const uint8_t mactext_font_6x10[96][10];

/* Spare shadow rows for lines that have not been scrolled onto the screen. */
#define PEND_MAX MT_ROWS
#define SROWS    (MT_ROWS + PEND_MAX)

/*
 * Shadow of the screen contents. Exported (non-static) so that test harnesses
 * can read the text from emulator memory via the ELF symbol: the first
 * MT_ROWS rows are the screen (rows below are scratch for jump scroll; for
 * a few ms during fast output the screen rows lag behind).
 */
char mactext_chars[SROWS][MT_COLS];
uint8_t mactext_attrs[SROWS][MT_COLS];
/* Number of characters written through mt_putc/mt_write (debug / tests). */
uint32_t mactext_putc_count;

static struct k_spinlock mt_lock;
static int cur_row, cur_col;
static int reg_top, reg_bot = MT_ROWS - 1;
static uint8_t cur_attr;
static bool cursor_on;
static bool attached;
static bool initialized;
static bool work_ready;
static printk_hook_fn_t prev_hook;

/* dirty column span [dmin, dmax] per shadow row; dmin > dmax: clean */
static uint8_t dmin[SROWS], dmax[SROWS];
static bool any_dirty;
/* rows outside [dirty_lo, dirty_hi] are clean (where flush searches) */
static uint8_t dirty_lo, dirty_hi = MT_ROWS - 1;
/* lines written below the screen, scrolled in by the next flush */
static int pend;
/* where the cursor block is drawn on the screen */
static bool drawn;
static int drawn_row, drawn_col;
static uint32_t last_jump; /* k_cycle_get_32() at the end of the last flush */
static uint32_t jump_win;  /* current jump scroll interval in cycles */
static bool flush_queued;  /* flush_work is scheduled */

/*
 * Cursor blink phase: true = block visible. Every write or cursor move
 * restarts the phase visible, so the cursor never disappears while typing;
 * the blink timer only toggles it while idle.
 */
static bool blink_visible = true;

static void flush_work_fn(struct k_work *w);
static K_WORK_DELAYABLE_DEFINE(flush_work, flush_work_fn);

static inline uint8_t *fb_line(int y)
{
	return (uint8_t *)(FB_BASE + (uintptr_t)y * FB_STRIDE);
}

static inline uint8_t *fb_row(int row)
{
	return fb_line(Y0 + row * MT_CELL_H);
}

static ALWAYS_INLINE void mark(int srow, int c0, int c1)
{
	if (c0 < dmin[srow]) {
		dmin[srow] = (uint8_t)c0;
	}
	if (c1 > dmax[srow]) {
		dmax[srow] = (uint8_t)c1;
	}
	if (srow < dirty_lo) {
		dirty_lo = (uint8_t)srow;
	}
	if (srow > dirty_hi) {
		dirty_hi = (uint8_t)srow;
	}
	any_dirty = true;
}

static inline void mark_clean(int srow)
{
	dmin[srow] = 0xFF;
	dmax[srow] = 0;
}

static void blank_srow(int srow)
{
	mtr_fill(mactext_chars[srow], ' ', MT_COLS);
	mtr_fill(mactext_attrs[srow], 0, MT_COLS);
}

/* Shadow row that the cursor row maps to (pending lines live below). */
static inline int cur_srow(void)
{
	return cur_row == reg_bot ? cur_row + pend : cur_row;
}

/* Draw one cell (or a span) of a screen row now. */
static void draw_span(int row, int c0, int c1)
{
	mtr_span(fb_row(row), mactext_chars[row], mactext_attrs[row], c0, c1,
		 (drawn && drawn_row == row) ? drawn_col : -1);
}

/* Remove the cursor block from the screen (lock held, no pending lines). */
static void cursor_erase_locked(void)
{
	if (drawn) {
		drawn = false;
		draw_span(drawn_row, drawn_col, drawn_col + 1);
	}
}

static void fill_rows(int top, int bottom)
{
	mtr_clear(fb_row(top), (size_t)(bottom - top + 1) * MT_CELL_H * FB_STRIDE);
}

/* Scroll the pending lines onto the screen (one frame buffer copy). */
static void apply_pending_locked(void)
{
	int n = pend, rows = reg_bot - reg_top + 1;

	if (n == 0) {
		return;
	}
	cursor_erase_locked();
	if (n < rows) {
		mtr_copy_up(fb_row(reg_top), fb_row(reg_top + n),
			    (size_t)(rows - n) * MT_CELL_H * FB_STRIDE);
		fill_rows(reg_bot - n + 1, reg_bot);
	} else {
		fill_rows(reg_top, reg_bot);
	}
	mtr_move(mactext_chars[reg_top], mactext_chars[reg_top + n], (size_t)rows * MT_COLS);
	mtr_move(mactext_attrs[reg_top], mactext_attrs[reg_top + n], (size_t)rows * MT_COLS);
	mtr_move(&dmin[reg_top], &dmin[reg_top + n], (size_t)rows);
	mtr_move(&dmax[reg_top], &dmax[reg_top + n], (size_t)rows);
	dirty_lo = 0;
	dirty_hi = MT_ROWS - 1;
	pend = 0;
}

/* Draw the cursor block where it belongs (marks the cells involved). */
static void cursor_sync_locked(void)
{
	bool want = cursor_on && blink_visible && cur_col < MT_COLS;

	if (drawn == want && (!want || (drawn_row == cur_row && drawn_col == cur_col))) {
		return;
	}
	if (drawn) {
		mark(drawn_row, drawn_col, drawn_col);
	}
	drawn = want;
	drawn_row = cur_row;
	drawn_col = cur_col;
	if (want) {
		mark(cur_row, cur_col, cur_col);
	}
}

#define JUMP_CYC ((uint32_t)((uint64_t)CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS * \
			      CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / 1000U))
#define JUMP_MAX_CYC ((uint32_t)(CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / 2U))

/*
 * Bring the screen up to date. The lock is released between rows so that
 * interrupts are not held off for a whole screen; anything written
 * meanwhile only adds dirty spans, which this loop then draws too.
 */
static k_spinlock_key_t flush_locked(k_spinlock_key_t key)
{
	uint32_t t0 = k_cycle_get_32();
	bool scrolled = pend > 0;

	for (;;) {
		int r;

		apply_pending_locked();
		cursor_sync_locked();
		if (!any_dirty) {
			break;
		}
		int hi = MIN(dirty_hi, MT_ROWS - 1);

		for (r = dirty_lo; r <= hi && dmin[r] > dmax[r]; r++) {
		}
		if (r > hi) {
			any_dirty = false;
			dirty_lo = MT_ROWS;
			dirty_hi = 0;
			break;
		}
		dirty_lo = (uint8_t)r;
		int c0 = dmin[r], c1 = dmax[r] + 1;

		mark_clean(r);
		draw_span(r, c0, c1);
		k_spin_unlock(&mt_lock, key);
		key = k_spin_lock(&mt_lock);
	}
	/*
	 * The jump scroll interval starts when the screen is up to date and is
	 * at least as long as the last scrolling flush took: when output comes
	 * faster than it can be drawn, more lines collect for the next jump
	 * and lines that scroll past are never drawn (like a terminal's jump
	 * scroll).
	 */
	last_jump = k_cycle_get_32();
	if (scrolled) {
		jump_win = CLAMP(last_jump - t0, JUMP_CYC, JUMP_MAX_CYC);
	}
	return key;
}

static void flush_work_fn(struct k_work *w)
{
	ARG_UNUSED(w);
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	flush_queued = false;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

/* Can a k_work be relied on to flush soon from this context? */
static bool can_defer(k_spinlock_key_t key)
{
	return work_ready && !k_is_pre_kernel() && !k_is_in_isr() &&
	       arch_irq_unlocked(key.key) && k_is_preempt_thread();
}

static void queue_flush(k_timeout_t delay)
{
	if (!flush_queued) {
		flush_queued = true;
		(void)k_work_schedule(&flush_work, delay);
	}
}

/*
 * After stream output: draw now, or leave it to the flush work (jump scroll
 * while output keeps coming, or text without a newline from mt_putc).
 */
static k_spinlock_key_t stream_done_locked(k_spinlock_key_t key, bool lazy)
{
	blink_visible = true;
	if (!any_dirty && pend == 0 && drawn && drawn_row == cur_row && drawn_col == cur_col) {
		return key;
	}
	if ((pend > 0 || lazy) && flush_queued && can_defer(key)) {
		return key; /* the queued flush draws it */
	}
	if (can_defer(key)) {
		if (pend > 0) {
			uint32_t since = k_cycle_get_32() - last_jump;

			if (since < jump_win) {
				queue_flush(K_CYC(jump_win - since));
				return key;
			}
		} else if (lazy) {
			queue_flush(K_MSEC(CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS));
			return key;
		}
	}
	return flush_locked(key);
}

/* Everything that is not plain stream output starts from an exact screen. */
static k_spinlock_key_t sync_locked(k_spinlock_key_t key)
{
	if (pend > 0 || any_dirty) {
		key = flush_locked(key);
	}
	return key;
}

/* Clear rows of the screen (no pending lines). */
static void clear_rows_locked(int top, int bottom)
{
	for (int r = top; r <= bottom; r++) {
		blank_srow(r);
		mark_clean(r);
	}
	if (drawn && drawn_row >= top && drawn_row <= bottom) {
		drawn = false;
	}
	fill_rows(top, bottom);
}

/* Immediate scroll of screen rows (no pending lines). */
static void scroll_locked(int top, int bottom, int n)
{
	int rows = bottom - top + 1;

	if (top < 0 || bottom >= MT_ROWS || top > bottom || n == 0) {
		return;
	}
	cursor_erase_locked();
	if (n >= rows || -n >= rows) {
		clear_rows_locked(top, bottom);
		return;
	}
	if (n > 0) {
		mtr_copy_up(fb_row(top), fb_row(top + n), (size_t)(rows - n) * MT_CELL_H * FB_STRIDE);
		mtr_move(mactext_chars[top], mactext_chars[top + n], (size_t)(rows - n) * MT_COLS);
		mtr_move(mactext_attrs[top], mactext_attrs[top + n], (size_t)(rows - n) * MT_COLS);
		mtr_move(&dmin[top], &dmin[top + n], (size_t)(rows - n));
		mtr_move(&dmax[top], &dmax[top + n], (size_t)(rows - n));
		dirty_lo = MIN(dirty_lo, (uint8_t)top);
		dirty_hi = MT_ROWS - 1;
		clear_rows_locked(bottom - n + 1, bottom);
	} else {
		n = -n;
		mtr_copy_down(fb_row(top + n), fb_row(top), (size_t)(rows - n) * MT_CELL_H * FB_STRIDE);
		memmove(mactext_chars[top + n], mactext_chars[top], (size_t)(rows - n) * MT_COLS);
		memmove(mactext_attrs[top + n], mactext_attrs[top], (size_t)(rows - n) * MT_COLS);
		memmove(&dmin[top + n], &dmin[top], (size_t)(rows - n));
		memmove(&dmax[top + n], &dmax[top], (size_t)(rows - n));
		dirty_hi = MT_ROWS - 1;
		clear_rows_locked(top, top + n - 1);
	}
}

static void newline_locked(void)
{
	cur_col = 0;
	if (cur_row == reg_bot) {
		if (reg_bot == MT_ROWS - 1) {
			/* jump scroll: the new line goes below the screen */
			if (pend == PEND_MAX) {
				apply_pending_locked();
			}
			pend++;
			blank_srow(reg_bot + pend);
			mark_clean(reg_bot + pend);
		} else {
			scroll_locked(reg_top, reg_bot, 1);
		}
	} else if (cur_row < MT_ROWS - 1) {
		cur_row++;
	}
}

/*
 * Minimal ANSI/VT100 subset (enough for Zephyr samples and shells):
 *   ESC [ r ; c H / f   cursor position (1-based)
 *   ESC [ n A/B/C/D      cursor up/down/forward/back
 *   ESC [ n J            erase display (0: to end, 2: all)
 *   ESC [ n K            erase line (0: to end, 1: to cursor, 2: all)
 *   ESC [ n m            SGR: 0 normal, 7 inverse, 27 not inverse
 *   ESC 7 / ESC 8, ESC [ s / ESC [ u   save / restore cursor (Zephyr shell)
 * Other sequences (e.g. ESC [ ? 7 h, colours) are swallowed.
 */
#define ANSI_MAX_PARAMS 4
static uint8_t esc_state; /* 0 none, 1 got ESC, 2 in CSI */
static uint8_t esc_nparam;
static uint16_t esc_param[ANSI_MAX_PARAMS];
static int saved_row, saved_col;

static void save_cursor_locked(void)
{
	saved_row = cur_row;
	saved_col = cur_col;
}

static void restore_cursor_locked(void)
{
	cur_row = CLAMP(saved_row, 0, MT_ROWS - 1);
	cur_col = CLAMP(saved_col, 0, MT_COLS);
}

static int esc_arg(int i, int def)
{
	return (i < esc_nparam && esc_param[i] != 0) ? esc_param[i] : def;
}

/* Blank cells c0..c1 of the cursor's row (shadow + dirty). */
static void clear_cells_locked(int c0, int c1)
{
	int s = cur_srow();

	mtr_fill(&mactext_chars[s][c0], ' ', (size_t)(c1 - c0 + 1));
	mtr_fill(&mactext_attrs[s][c0], 0, (size_t)(c1 - c0 + 1));
	mark(s, c0, c1);
}

static void csi_final_locked(unsigned char f)
{
	int n;

	/* only sequences that stay on the cursor row work on pending lines */
	if (pend > 0 && f != 'K' && f != 'C' && f != 'D' && f != 'm' && f != 's') {
		apply_pending_locked();
	}
	switch (f) {
	case 'H':
	case 'f':
		cur_row = CLAMP(esc_arg(0, 1) - 1, 0, MT_ROWS - 1);
		cur_col = CLAMP(esc_arg(1, 1) - 1, 0, MT_COLS - 1);
		break;
	case 'A':
		cur_row = MAX(cur_row - esc_arg(0, 1), 0);
		break;
	case 'B':
		cur_row = MIN(cur_row + esc_arg(0, 1), MT_ROWS - 1);
		break;
	case 'C':
		cur_col = MIN(cur_col + esc_arg(0, 1), MT_COLS - 1);
		break;
	case 'D':
		cur_col = MAX(cur_col - esc_arg(0, 1), 0);
		break;
	case 'J':
		n = esc_arg(0, 0);
		if (n == 2 || n == 3) {
			clear_rows_locked(0, MT_ROWS - 1);
		} else if (n == 0) {
			if (cur_col < MT_COLS) {
				clear_cells_locked(cur_col, MT_COLS - 1);
			}
			if (cur_row < MT_ROWS - 1) {
				clear_rows_locked(cur_row + 1, MT_ROWS - 1);
			}
		} else if (n == 1) {
			if (cur_row > 0) {
				clear_rows_locked(0, cur_row - 1);
			}
			clear_cells_locked(0, MIN(cur_col, MT_COLS - 1));
		}
		break;
	case 'K':
		n = esc_arg(0, 0);
		if (n == 0 && cur_col < MT_COLS) {
			clear_cells_locked(cur_col, MT_COLS - 1);
		} else if (n == 1) {
			clear_cells_locked(0, MIN(cur_col, MT_COLS - 1));
		} else if (n == 2) {
			clear_cells_locked(0, MT_COLS - 1);
		}
		break;
	case 's':
		save_cursor_locked();
		break;
	case 'u':
		restore_cursor_locked();
		break;
	case 'm':
		for (int i = 0; i < MAX(esc_nparam, 1); i++) {
			int p = i < esc_nparam ? esc_param[i] : 0;

			if (p == 0 || p == 27) {
				cur_attr &= ~MT_ATTR_INVERSE;
			} else if (p == 7) {
				cur_attr |= MT_ATTR_INVERSE;
			}
		}
		break;
	default:
		break;
	}
}

/* Returns true if c was consumed by the escape-sequence parser. */
static bool ansi_locked(unsigned char c)
{
	if (esc_state == 1) {
		if (c == '[') {
			esc_state = 2;
			esc_nparam = 0;
			memset(esc_param, 0, sizeof(esc_param));
		} else {
			if (c == '7') {
				save_cursor_locked();
			} else if (c == '8') {
				apply_pending_locked();
				restore_cursor_locked();
			}
			esc_state = 0; /* other ESC x: ignore */
		}
		return true;
	}
	/* CSI */
	if (c >= '0' && c <= '9') {
		if (esc_nparam == 0) {
			esc_nparam = 1;
		}
		if (esc_nparam <= ANSI_MAX_PARAMS) {
			uint16_t *p = &esc_param[esc_nparam - 1];

			*p = (uint16_t)MIN(*p * 10U + (c - '0'), 999U);
		}
	} else if (c == ';') {
		if (esc_nparam == 0) {
			esc_nparam = 1;
		}
		if (esc_nparam < ANSI_MAX_PARAMS + 1) {
			esc_nparam++;
		}
	} else if (c == '?' || c == ' ') {
		/* private / intermediate: ignore */
	} else {
		esc_nparam = MIN(esc_nparam, ANSI_MAX_PARAMS);
		if (c >= 0x40 && c <= 0x7e) {
			csi_final_locked(c);
		}
		esc_state = 0;
	}
	return true;
}

static void putc_locked(unsigned char c)
{
	if (esc_state != 0 && ansi_locked(c)) {
		return;
	}
	if (c >= 0x20) {
		int s;

		if (cur_col >= MT_COLS) {
			newline_locked();
		}
		s = cur_srow();
		mactext_chars[s][cur_col] = (char)c;
		mactext_attrs[s][cur_col] = cur_attr;
		mark(s, cur_col, cur_col);
		cur_col++;
		return;
	}
	switch (c) {
	case 0x1b:
		esc_state = 1;
		return;
	case '\n':
		newline_locked();
		return;
	case '\r':
		cur_col = 0;
		return;
	case '\b':
		if (cur_col > 0) {
			cur_col--;
		}
		return;
	case '\t':
		do {
			putc_locked(' ');
		} while (cur_col % 8 != 0 && cur_col < MT_COLS);
		return;
	case '\f':
		apply_pending_locked();
		clear_rows_locked(0, MT_ROWS - 1);
		cur_row = reg_top;
		cur_col = 0;
		return;
	default:
		return; /* \a and other controls */
	}
}

void mt_putc(char c)
{
	unsigned char u = (unsigned char)c;
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	if (!initialized) {
		k_spin_unlock(&mt_lock, key);
		return;
	}
	mactext_putc_count++;
	if (u >= 0x20 && esc_state == 0 && cur_col < MT_COLS && flush_queued) {
		/* printk fast path: the queued flush (or the next newline) draws it */
		int r = cur_srow();

		mactext_chars[r][cur_col] = (char)u;
		mactext_attrs[r][cur_col] = cur_attr;
		mark(r, cur_col, cur_col);
		cur_col++;
		blink_visible = true;
	} else {
		putc_locked(u);
		key = stream_done_locked(key, u != '\n');
	}
	k_spin_unlock(&mt_lock, key);
}

void mt_write(const char *s, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	if (initialized) {
		mactext_putc_count += len;
		while (len > 0) {
			unsigned char c = (unsigned char)*s;

			if (c < 0x20 || esc_state != 0) {
				putc_locked(c);
				s++;
				len--;
				continue;
			}
			/* run of printable characters: one copy, one dirty span */
			if (cur_col >= MT_COLS) {
				newline_locked();
			}
			size_t n = 1;
			size_t room = MT_COLS - cur_col;
			int r = cur_srow();

			while (n < len && n < room && (unsigned char)s[n] >= 0x20) {
				n++;
			}
			mtr_move(&mactext_chars[r][cur_col], s, n);
			mtr_fill(&mactext_attrs[r][cur_col], cur_attr, n);
			mark(r, cur_col, cur_col + (int)n - 1);
			cur_col += (int)n;
			s += n;
			len -= n;
		}
		key = stream_done_locked(key, false);
	}
	k_spin_unlock(&mt_lock, key);
}

void mt_puts(const char *s)
{
	mt_write(s, strlen(s));
}

void mt_flush(void)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

static inline bool cell_ok(int row, int col)
{
	return row >= 0 && row < MT_ROWS && col >= 0 && col < MT_COLS;
}

void mt_put_run(int row, int col, const char *s, int n, uint8_t attr)
{
	if (!cell_ok(row, col) || n <= 0) {
		return;
	}
	n = MIN(n, MT_COLS - col);
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	for (int i = 0; i < n; i++) {
		mactext_chars[row][col + i] = s[i];
		mactext_attrs[row][col + i] = attr;
	}
	/*
	 * The screen is in sync and the cursor does not move: draw the span
	 * directly (draw_span keeps the cursor block). Games and status lines
	 * call this for single cells, so the flush bookkeeping matters.
	 */
	draw_span(row, col, col + n);
	k_spin_unlock(&mt_lock, key);
}

void mt_put_cell(int row, int col, char c, uint8_t attr)
{
	mt_put_run(row, col, &c, 1, attr);
}

void mt_put_str(int row, int col, const char *s, uint8_t attr)
{
	mt_put_run(row, col, s, (int)strnlen(s, MT_COLS), attr);
}

char mt_get_cell(int row, int col, uint8_t *attr)
{
	char c;

	if (!cell_ok(row, col)) {
		return 0;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	if (attr != NULL) {
		*attr = mactext_attrs[row][col];
	}
	c = mactext_chars[row][col];
	k_spin_unlock(&mt_lock, key);
	return c;
}

void mt_clear(void)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	clear_rows_locked(0, MT_ROWS - 1);
	cur_row = cur_col = 0;
	blink_visible = true;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_clear_rows(int top, int bottom)
{
	if (top < 0 || bottom >= MT_ROWS || top > bottom) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	clear_rows_locked(top, bottom);
	blink_visible = true;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_clear_eol(int row, int col)
{
	if (!cell_ok(row, col)) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	mtr_fill(&mactext_chars[row][col], ' ', (size_t)(MT_COLS - col));
	mtr_fill(&mactext_attrs[row][col], 0, (size_t)(MT_COLS - col));
	mark(row, col, MT_COLS - 1);
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_set_row_attr(int row, uint8_t attr)
{
	if (row < 0 || row >= MT_ROWS) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	mtr_fill(mactext_attrs[row], attr, MT_COLS);
	mark(row, 0, MT_COLS - 1);
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_scroll(int top, int bottom, int n)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	scroll_locked(top, bottom, n);
	blink_visible = true;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_set_region(int top, int bottom)
{
	if (top < 0 || bottom >= MT_ROWS || top > bottom) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	reg_top = top;
	reg_bot = bottom;
	if (cur_row < top || cur_row > bottom) {
		cur_row = top;
		cur_col = 0;
		blink_visible = true;
	}
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_goto(int row, int col)
{
	if (row < 0 || row >= MT_ROWS || col < 0 || col > MT_COLS) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	cur_row = row;
	cur_col = col;
	blink_visible = true;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
}

void mt_get_cursor(int *row, int *col)
{
	*row = cur_row;
	*col = cur_col;
}

#if CONFIG_MAC_TEXT_CONSOLE_CURSOR_BLINK_MS > 0
static void blink_fn(struct k_timer *t)
{
	ARG_UNUSED(t);
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	/* While output is pending the flush work redraws the cursor anyway. */
	if (initialized && cursor_on && pend == 0) {
		blink_visible = !blink_visible;
		key = flush_locked(key);
	}
	k_spin_unlock(&mt_lock, key);
}

static K_TIMER_DEFINE(blink_timer, blink_fn, NULL);
#endif

void mt_cursor_show(bool show)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	cursor_on = show;
	blink_visible = true;
	key = flush_locked(key);
	k_spin_unlock(&mt_lock, key);
#if CONFIG_MAC_TEXT_CONSOLE_CURSOR_BLINK_MS > 0
	if (show) {
		k_timer_start(&blink_timer, K_MSEC(CONFIG_MAC_TEXT_CONSOLE_CURSOR_BLINK_MS),
			      K_MSEC(CONFIG_MAC_TEXT_CONSOLE_CURSOR_BLINK_MS));
	} else {
		k_timer_stop(&blink_timer);
	}
#endif
}

void mt_set_attr(uint8_t attr)
{
	cur_attr = attr;
}

void mt_bell(void)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	k_spin_unlock(&mt_lock, key);

	/* Invert the whole screen twice, ~50 ms apart (busy wait, any context). */
	for (int pass = 0; pass < 2; pass++) {
		key = k_spin_lock(&mt_lock);

		for (int y = 0; y < FB_H; y++) {
			uint32_t *d = (uint32_t *)fb_line(y);

			for (int i = 0; i < FB_STRIDE / 4; i++) {
				d[i] = ~d[i];
			}
		}
		k_spin_unlock(&mt_lock, key);
		if (pass == 0) {
			k_busy_wait(50000);
		}
	}
}

void mt_draw_hline(int y, int x0, int x1)
{
	if (y < 0 || y >= FB_H) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	uint8_t *p = fb_line(y);

	for (int x = MAX(x0, 0); x <= MIN(x1, FB_W - 1); x++) {
		p[x >> 3] |= (uint8_t)(0x80U >> (x & 7));
	}
	k_spin_unlock(&mt_lock, key);
}

int mt_draw_bitmap(int x, int y, int w, int h, const uint8_t *bits)
{
	int stride = w / 8;
	int skip = 0;

	if ((x % 8) != 0 || (w % 8) != 0 || w <= 0 || h <= 0 || x < 0 || x + w > FB_W) {
		return -EINVAL;
	}
	if (y < 0) { /* clip at the top (e.g. partly scrolled away) */
		skip = -y;
		y = 0;
	}
	if (y + h - skip > FB_H) {
		h = FB_H - y + skip;
	}
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	key = sync_locked(key);
	for (int r = skip; r < h; r++) {
		memcpy(fb_line(y + r - skip) + x / 8, bits + (size_t)r * stride, (size_t)stride);
	}
	k_spin_unlock(&mt_lock, key);
	return 0;
}

static int mt_console_out(int c)
{
	if (attached) {
		mt_putc((char)c);
	}
	if (prev_hook != NULL) {
		prev_hook(c); /* the UART console adds its own CR */
	}
	return c;
}

void mt_console_attach(bool attach)
{
	if (!attach) {
		/* whoever takes over the screen starts from a finished one */
		mt_flush();
	}
	attached = attach;
}

static int mactext_init(void)
{
	k_spinlock_key_t key = k_spin_lock(&mt_lock);

	mtr_init(mactext_font_6x10);
	/* White screen (including the margins), empty grid. */
	for (int y = 0; y < FB_H; y++) {
		memset(fb_line(y), 0, FB_STRIDE);
	}
	for (int r = 0; r < SROWS; r++) {
		blank_srow(r);
		mark_clean(r);
	}
	cur_row = cur_col = 0;
	reg_top = 0;
	reg_bot = MT_ROWS - 1;
	jump_win = JUMP_CYC;
	initialized = true;
	k_spin_unlock(&mt_lock, key);

#ifdef CONFIG_MAC_TEXT_CONSOLE_PRINTK
	attached = true;
	prev_hook = __printk_get_hook();
	__printk_hook_install(mt_console_out);
	__stdout_hook_install(mt_console_out);
#endif
	return 0;
}

/* After the UART console (CONFIG_CONSOLE_INIT_PRIORITY), so it can be chained. */
SYS_INIT(mactext_init, PRE_KERNEL_1, CONFIG_MAC_TEXT_CONSOLE_INIT_PRIORITY);

/* From here on the system work queue runs and can do deferred flushes. */
static int mactext_work_init(void)
{
	work_ready = true;
	return 0;
}

SYS_INIT(mactext_work_init, APPLICATION, 0);
