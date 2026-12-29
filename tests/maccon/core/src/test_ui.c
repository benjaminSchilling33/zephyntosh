#include <stdio.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <maccon/maccon.h>
#include <maccon/ui.h>
#include "fake_mactext.h"

#define LINES 200
#define LMAX  300

static uint8_t sbm[SB_MEM_SIZE(LINES, FM_COLS)];
static char lb[LMAX + 1], st[LMAX + 1], sh[LMAX + 1], hp[1024];
static char shadow[FM_ROWS * FM_COLS];

static char sent[512];
static size_t nsent;
static char lastcmd[64];
static int last_action = -1;

static void cb_send(void *ctx, const uint8_t *b, size_t n)
{
	ARG_UNUSED(ctx);
	if (nsent + n < sizeof(sent)) {
		memcpy(sent + nsent, b, n);
		nsent += n;
		sent[nsent] = 0;
	}
}

static void cb_local(void *ctx, const char *cmd)
{
	ARG_UNUSED(ctx);
	strncpy(lastcmd, cmd, sizeof(lastcmd) - 1);
}

static void cb_action(void *ctx, enum ui_action a)
{
	ARG_UNUSED(ctx);
	last_action = (int)a;
}

static const struct ui_cb cb = {.send = cb_send, .local_cmd = cb_local, .action = cb_action};

static struct ui u;

static void setup_ui(struct term *t)
{
	struct ui_mem m = {
		.sb = sbm, .sb_lines = LINES, .line = lb, .stash = st, .shown = sh,
		.line_max = LMAX, .hist = hp, .hist_size = sizeof(hp), .hist_max = 8,
		.shadow = shadow,
	};

	nsent = 0;
	sent[0] = 0;
	lastcmd[0] = 0;
	last_action = -1;
	ui_init(&u, t, &cb, &m);
}

static void before(void *f)
{
	ARG_UNUSED(f);
	fm_reset();
	setup_ui(maccon_term_mactext());
	ui_flush(&u);
}

static void srv(const char *s)
{
	ui_server_data(&u, s, strlen(s));
	ui_flush(&u);
}

static void key(uint16_t c, uint8_t mods)
{
	ui_key(&u, (struct mc_key){c, mods});
	ui_flush(&u);
}

static void type(const char *s)
{
	while (*s) {
		key((uint8_t)*s++, 0);
	}
}

static const char banner[] = "====\r\n  opencode via macterm  -  /help for commands\r\n====\r\n"
			     "\r\n> ";

static void connect_and_autosize(void)
{
	ui_set_status(&u, "CONNECTED", "host:2424", NULL);
	ui_connected(&u, true);
	srv(banner);
	zassert_str_equal(sent, "/width 84\r\n/rows 30\r\n");
	nsent = 0;
	sent[0] = 0;
	srv("screen: 84x34\r\n\r\n> scr");
	srv("een: 84x30\r\n\r\n> ");
	zassert_equal(u.suppress, 0);
	zassert_false(u.busy);
}

ZTEST(ui, test_layout)
{
	zassert_not_null(strstr(fm_row(0), "maccon"));
	zassert_not_null(strstr(fm_row(0), "OFFLINE"));
	zassert_true(fm.inv[0][0] && fm.inv[0][84], "status bar inverse");
	zassert_equal(fm.rule_row, 31);
	zassert_false(fm.console_attached, "printk detached from the screen");
	zassert_str_equal(fm_row(32), ">");
	zassert_str_equal(fm_row(1), "");
	zassert_str_equal(fm_row(30), "");
	zassert_false(fm.inv[5][0]);
	zassert_equal(fm.cur_row, 32);
	zassert_equal(fm.cur_col, 2);
	zassert_equal(ui_server_width(&u), 84);
	zassert_equal(ui_server_rows(&u), 30);
}

ZTEST(ui, test_banner_autosize_hidden)
{
	connect_and_autosize();
	zassert_str_equal(fm_row(30), ">", "prompt stays at the bottom: '%s'", fm_row(30));
	zassert_str_equal(fm_row(29), "");
	zassert_str_equal(fm_row(28), "====");
	zassert_str_equal(fm_row(27), "  opencode via macterm  -  /help for commands");
	zassert_not_null(strstr(fm_row(0), "ready"));
	zassert_not_null(strstr(fm_row(0), "host:2424"));
	for (int r = 1; r <= 30; r++) {
		zassert_is_null(strstr(fm_row(r), "screen:"), "autosize reply visible");
	}
}

ZTEST(ui, test_type_submit_echo)
{
	connect_and_autosize();
	type("hi there");
	zassert_str_equal(fm_row(32), "> hi there");
	zassert_equal(fm.cur_col, 10);
	key('\r', 0);
	zassert_str_equal(sent, "hi there\r\n");
	zassert_str_equal(fm_row(32), ">");
	zassert_str_equal(fm_row(29), "> hi there", "local echo after the prompt");
	zassert_true(u.busy);
	zassert_not_null(strstr(fm_row(0), "busy"));
	srv("\r\nHello!\r\n\r\n\r\n> ");
	zassert_false(u.busy);
	zassert_str_equal(fm_row(30), ">");
	zassert_str_equal(fm_row(27), "Hello!");
	/* history */
	key(MC_KEY_UP, 0);
	zassert_str_equal(fm_row(32), "> hi there");
}

ZTEST(ui, test_cancel_keys)
{
	connect_and_autosize();
	type("abc");
	key(MC_CTRL('C'), 0);
	zassert_equal(nsent, 1);
	zassert_equal(sent[0], 3);
	zassert_str_equal(fm_row(32), ">", "input cleared");
	key('.', MC_MOD_CMD);
	zassert_equal(nsent, 2);
	zassert_equal(sent[1], 3);
}

ZTEST(ui, test_scroll_uses_block_move)
{
	char b[32];
	unsigned long g0;
	int s0;

	connect_and_autosize();
	for (int i = 0; i < 40; i++) {
		snprintf(b, sizeof(b), "line %d\r\n", i);
		srv(b);
	}
	zassert_str_equal(fm_row(29), "line 39");
	s0 = fm.scrolls;
	g0 = fm.glyphs;
	srv("line 40\r\n");
	zassert_equal(fm.scrolls, s0 + 1, "one scroll per new line batch");
	zassert_true(fm.glyphs - g0 < 85, "only the changed line is drawn (%lu)", fm.glyphs - g0);
	/* a burst of lines in one flush scrolls once */
	s0 = fm.scrolls;
	ui_server_data(&u, "a\r\nb\r\nc\r\n", 9);
	ui_flush(&u);
	zassert_equal(fm.scrolls, s0 + 1);
	zassert_str_equal(fm_row(27), "a");
	zassert_str_equal(fm_row(29), "c");
}

ZTEST(ui, test_scrollback_view)
{
	char b[32];

	connect_and_autosize();
	for (int i = 0; i < 100; i++) {
		snprintf(b, sizeof(b), "line %d\r\n", i);
		srv(b);
	}
	/* live: bottom row is the empty current line, row 29 = line 99;
	 * "line 0" went onto the prompt line (abs 4), so line i = abs 4 + i */
	zassert_str_equal(fm_row(29), "line 99");
	key(MC_KEY_PGUP, 0);
	zassert_equal(u.view, 29);
	zassert_str_equal(fm_row(30), "line 71");
	zassert_not_null(strstr(fm_row(0), "SCROLLED -29"));
	/* new output keeps the view still */
	srv("new 1\r\nnew 2\r\n");
	zassert_str_equal(fm_row(30), "line 71");
	zassert_not_null(strstr(fm_row(0), "(2 new)"), "%s", fm_row(0));
	key(MC_KEY_DOWN, MC_MOD_CMD);
	zassert_str_equal(fm_row(30), "line 72");
	/* top of the stored history */
	key(MC_KEY_HOME, MC_MOD_CMD);
	zassert_equal(u.view, sb_count(&u.sb) - 30);
	key(MC_KEY_END, MC_MOD_CMD);
	zassert_equal(u.view, 0);
	zassert_str_equal(fm_row(29), "new 2");
	zassert_is_null(strstr(fm_row(0), "SCROLLED"));
}

ZTEST(ui, test_soft_wrap_on_screen)
{
	char b[120];

	connect_and_autosize();
	srv("\r\n");
	memset(b, 'a', 100);
	strcpy(b + 100, "\r\n");
	srv(b);
	zassert_equal(strlen(fm_row(28)), 85);
	zassert_equal(strlen(fm_row(29)), 15);
}

ZTEST(ui, test_session_tracking)
{
	connect_and_autosize();
	srv("session : ses_abc123\r\ndir     : /x\r\n\r\n> ");
	zassert_not_null(strstr(fm_row(0), "ses_abc123"));
	srv("Next prompt starts a new session.\r\n\r\n> ");
	zassert_is_null(strstr(fm_row(0), "ses_abc123"));
	srv("Resumed ses_zz9  (dir /tmp)\r\n\r\n> ");
	zassert_not_null(strstr(fm_row(0), "ses_zz9"));
}

ZTEST(ui, test_password_masked)
{
	ui_connected(&u, true);
	srv("Password: ");
	type("secret");
	key('\r', 0);
	zassert_str_equal(sent, "secret\r\n");
	zassert_str_equal(fm_row(29), "Password: ****");
	zassert_equal(u.le.hcount, 0, "password not in history");
}

ZTEST(ui, test_local_commands_and_offline)
{
	type(":frob x");
	key('\r', 0);
	zassert_str_equal(lastcmd, "frob x");
	zassert_equal(nsent, 0);
	type("hello");
	key('\r', 0);
	zassert_equal(nsent, 0, "nothing sent while offline");
	zassert_not_null(strstr(fm_row(29), "not connected"), "%s", fm_row(29));
	type(":clear");
	key('\r', 0);
	zassert_str_equal(fm_row(29), "");
	connect_and_autosize();
	type("::literal");
	key('\r', 0);
	zassert_str_equal(sent, ":literal\r\n");
	type("/quit");
	key('\r', 0);
	zassert_equal(last_action, UI_ACT_QUIT_SENT);
	key('r', MC_MOD_CMD);
	zassert_equal(last_action, UI_ACT_RECONNECT);
}

ZTEST(ui, test_long_input_hscroll)
{
	for (int i = 0; i < 200; i++) {
		key((uint16_t)('a' + i % 26), 0);
	}
	zassert_equal(fm_row(32)[0], '<');
	zassert_equal(fm.cur_row, 33);
	zassert_equal(fm.cur_col, 84, "cursor in the last cell");
	key(MC_KEY_HOME, 0);
	zassert_equal(fm_row(32)[0], '>');
	zassert_equal(fm_row(32)[2], 'a');
	zassert_equal(fm.cur_row, 32);
	zassert_equal(fm.cur_col, 2);
}

ZTEST(ui, test_bell)
{
	srv("ding\a\r\n");
	zassert_equal(fm.bells, 1);
}

ZTEST(ui, test_full_redraw)
{
	connect_and_autosize();
	memset(fm.cell, '#', sizeof(fm.cell));
	key(MC_CTRL('L'), 0);
	zassert_str_equal(fm_row(30), ">");
	zassert_str_equal(fm_row(28), "====");
	zassert_str_equal(fm_row(5), "");
}

ZTEST_SUITE(ui, NULL, NULL, before, NULL, NULL);

/* ------------------------------------------------------ stream mode --- */

static char sout[2048];
static size_t nsout;

static void s_write(struct term *t, const char *s, size_t n)
{
	ARG_UNUSED(t);
	if (nsout + n < sizeof(sout)) {
		memcpy(sout + nsout, s, n);
		nsout += n;
		sout[nsout] = 0;
	}
}

static const struct term_ops s_ops = {.write = s_write};
static struct term s_term = {.ops = &s_ops, .cols = 80, .rows = 24, .caps = 0};

static void before_stream(void *f)
{
	ARG_UNUSED(f);
	nsout = 0;
	sout[0] = 0;
	setup_ui(&s_term);
}

ZTEST(ui_stream, test_stream_echo_and_output)
{
	zassert_false(u.grid);
	ui_connected(&u, true);
	srv("banner\r\n\r\n> ");
	zassert_str_equal(sent, "/width 79\r\n/rows 24\r\n");
	srv("screen: 79x34\r\n\r\n> screen: 79x24\r\n\r\n> ");
	zassert_str_equal(sout, "banner\r\n\r\n> ");
	nsout = 0;
	nsent = 0;
	type("ab");
	zassert_str_equal(sout, "ab");
	key(0x7f, 0);
	zassert_str_equal(sout, "ab\b \b");
	nsout = 0;
	srv("[x]\r\n");
	/* input erased, output printed, input repainted */
	zassert_str_equal(sout, "\b \b[x]\r\na");
	nsout = 0;
	key('\r', 0);
	zassert_str_equal(sout, "\r\n");
	zassert_str_equal(sent, "a\r\n");
}

ZTEST(ui_stream, test_stream_cursor_edit)
{
	ui_connected(&u, true);
	type("acd");
	key(MC_KEY_LEFT, 0);
	key(MC_KEY_LEFT, 0);
	nsout = 0;
	type("b");
	/* rewrites the tail and moves back */
	zassert_str_equal(sout, "bcd\b\b");
	zassert_str_equal(u.le.buf, "abcd");
}

ZTEST(ui_stream, test_stream_msg)
{
	srv("partial");
	nsout = 0;
	ui_msg(&u, "note");
	zassert_str_equal(sout, "\r\n[note]\r\n");
}

ZTEST_SUITE(ui_stream, NULL, NULL, before_stream, NULL, NULL);
