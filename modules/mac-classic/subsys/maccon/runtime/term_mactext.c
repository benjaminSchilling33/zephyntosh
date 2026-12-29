/*
 * maccon GRID backend on the Mac frame buffer text console of the
 * mac-classic board (driver drivers/console/mactext.c, API <mac/mactext.h>).
 *
 * Functions used: mt_put_run, mt_clear_eol, mt_scroll, mt_goto,
 * mt_cursor_show, mt_draw_hline, mt_bell, mt_console_attach.
 * The driver keeps its own shadow buffer and takes its own spinlock, so no
 * locking is needed here.
 */
#include <zephyr/sys/util.h>
#include <maccon/maccon.h>
#include <mac/mactext.h>

/*
 * Pixel origin of the text grid. drivers/console/mactext.c uses a 1-pixel
 * margin (X0/Y0) but does not export it; only mt_draw_hline() needs it.
 */
#define MT_PIX_X0 1
#define MT_PIX_Y0 1

static void mt_put(struct term *t, int row, int col, const char *s, int n, uint8_t attr)
{
	uint8_t a = (attr & TERM_ATTR_INVERSE) ? MT_ATTR_INVERSE : MT_ATTR_NORMAL;

	ARG_UNUSED(t);
	mt_put_run(row, col, s, n, a); /* one span, drawn in one go */
}

static void mt_clr_eol(struct term *t, int row, int col, uint8_t attr)
{
	ARG_UNUSED(t);
	if (attr & TERM_ATTR_INVERSE) {
		static const char blanks[MT_COLS] = {[0 ... MT_COLS - 1] = ' '};

		mt_put_run(row, col, blanks, MT_COLS - col, MT_ATTR_INVERSE);
	} else {
		mt_clear_eol(row, col);
	}
}

static void mt_scrl(struct term *t, int top, int bottom, int n)
{
	ARG_UNUSED(t);
	mt_scroll(top, bottom, n);
}

static void mt_cursor(struct term *t, int row, int col, bool visible)
{
	ARG_UNUSED(t);
	if (visible) {
		mt_goto(row, col);
	}
	mt_cursor_show(visible);
}

static void mt_rule(struct term *t, int row)
{
	ARG_UNUSED(t);
	/* Blank the row (also erases an old rule), then a pixel line through
	 * its middle. The rule row is never scrolled by maccon.
	 */
	mt_clear_eol(row, 0);
	mt_draw_hline(MT_PIX_Y0 + row * MT_CELL_H + MT_CELL_H / 2,
		      MT_PIX_X0, MT_PIX_X0 + MT_COLS * MT_CELL_W - 1);
}

static void mt_bel(struct term *t)
{
	ARG_UNUSED(t);
	mt_bell();
}

static const struct term_ops mt_ops = {
	.put = mt_put,
	.clear_eol = mt_clr_eol,
	.scroll = mt_scrl,
	.cursor = mt_cursor,
	.rule = mt_rule,
	.bell = mt_bel,
};

static struct term mt_term = {
	.ops = &mt_ops,
	.caps = TERM_CAP_GRID | TERM_CAP_RULE,
	.cols = MT_COLS,
	.rows = MT_ROWS,
};

struct term *maccon_term_mactext(void)
{
	/* maccon owns the screen from now on: printk/stdout only go to the
	 * previous hook (SCC UART console).
	 */
	mt_console_attach(false);
	mt_cursor_show(false);
	return &mt_term;
}
