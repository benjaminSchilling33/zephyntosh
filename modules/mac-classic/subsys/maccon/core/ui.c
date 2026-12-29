/* maccon user interface, see maccon/ui.h */
#include <stdio.h>
#include <string.h>
#include <maccon/ui.h>
#include <maccon/telnet.h>

#define MAX_GRID_ROWS 64
#define MAX_GRID_COLS 250

static void copy_str(char *dst, size_t sz, const char *src)
{
	size_t n = strlen(src);

	if (n >= sz) {
		n = sz - 1;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

static inline void mark_row(struct ui *u, int r)
{
	if (r >= 0 && r < MAX_GRID_ROWS) {
		u->dirty_rows |= (uint64_t)1 << r;
	}
}

static void mark_rows(struct ui *u, int a, int b)
{
	for (int r = a; r <= b; r++) {
		mark_row(u, r);
	}
}

static inline void mark_status(struct ui *u)
{
	mark_row(u, 0);
}

static inline void mark_input(struct ui *u)
{
	if (u->grid) {
		mark_rows(u, u->in_top, u->in_top + u->in_rows - 1);
	}
}

/* ------------------------------------------------------------ stream --- */

static void sw(struct ui *u, const char *s, size_t n)
{
	if (n && u->t->ops->write) {
		u->t->ops->write(u->t, s, n);
	}
}

static void srep(struct ui *u, char c, int n)
{
	char b[16];

	memset(b, c, sizeof(b));
	while (n > 0) {
		int m = n > 16 ? 16 : n;

		sw(u, b, (size_t)m);
		n -= m;
	}
}

static void stream_sync(struct ui *u)
{
	const char *b = u->le.buf;
	uint16_t len = u->le.len, cur = u->le.cur, p = 0;

	if (u->server_echo) {
		return;
	}
	while (p < len && p < u->shown_len && u->shown[p] == b[p]) {
		p++;
	}
	if (u->shown_cur > p) {
		srep(u, '\b', u->shown_cur - p);
	} else if (u->shown_cur < p) {
		sw(u, u->shown + u->shown_cur, (size_t)(p - u->shown_cur));
	}
	sw(u, b + p, (size_t)(len - p));
	if (u->shown_len > len) {
		srep(u, ' ', u->shown_len - len);
		srep(u, '\b', u->shown_len - len);
	}
	srep(u, '\b', len - cur);
	memcpy(u->shown, b, len);
	u->shown_len = len;
	u->shown_cur = cur;
	if (len) {
		u->stream_bol = false;
	}
}

static void stream_erase(struct ui *u)
{
	srep(u, '\b', u->shown_cur);
	srep(u, ' ', u->shown_len);
	srep(u, '\b', u->shown_len);
	u->shown_len = u->shown_cur = 0;
}

/* Finish the visible input line (cursor to its end + newline). */
static void stream_commit_line(struct ui *u)
{
	if (u->shown_cur < u->shown_len) {
		sw(u, u->shown + u->shown_cur, (size_t)(u->shown_len - u->shown_cur));
	}
	sw(u, "\r\n", 2);
	u->shown_len = u->shown_cur = 0;
	u->stream_bol = true;
}

/* -------------------------------------------------------------- grid --- */

static uint32_t max_view(const struct ui *u)
{
	uint32_t c = sb_count(&u->sb);

	return c > (uint32_t)u->out_rows ? c - (uint32_t)u->out_rows : 0;
}

/* Append local text to the scrollback, keeping a scrolled-back view put. */
static void grid_emit(struct ui *u, const char *s, size_t n)
{
	uint32_t before = u->sb.last;

	sb_write(&u->sb, s, n);
	if (u->view > 0 && u->sb.last != before) {
		uint32_t added = u->sb.last - before;
		uint32_t mv = max_view(u);

		u->view += added;
		u->view_new += added;
		if (u->view > mv) {
			u->view = mv;
		}
		mark_status(u);
	}
}

void ui_scroll(struct ui *u, int lines)
{
	int64_t v = (int64_t)u->view + lines;
	uint32_t mv;

	if (!u->grid) {
		return;
	}
	mv = max_view(u);
	if (v < 0) {
		v = 0;
	}
	if (v > (int64_t)mv) {
		v = mv;
	}
	u->view = (uint32_t)v;
	if (u->view == 0) {
		u->view_new = 0;
	}
	mark_status(u);
}

void ui_scroll_live(struct ui *u)
{
	ui_scroll(u, -(int)u->view);
	u->view = 0;
	u->view_new = 0;
}

/* --------------------------------------------------------------- api --- */

void ui_init(struct ui *u, struct term *t, const struct ui_cb *cb, const struct ui_mem *m)
{
	memset(u, 0, sizeof(*u));
	u->t = t;
	u->cb = *cb;
	u->grid = (t->caps & TERM_CAP_GRID) && m->shadow && t->rows >= 6 &&
		  t->rows <= MAX_GRID_ROWS && t->cols <= MAX_GRID_COLS;
	sb_init(&u->sb, m->sb, m->sb_lines, t->cols > MAX_GRID_COLS ? MAX_GRID_COLS : t->cols);
	le_init(&u->le, m->line, m->stash, m->line_max, m->hist, m->hist_size, m->hist_max);
	u->shown = m->shown;
	u->shadow = m->shadow;
	u->stream_bol = true;
	u->autosize = true;
	u->width_margin = 1;
	copy_str(u->state, sizeof(u->state), "OFFLINE");
	if (u->grid) {
		int R = t->rows;

		u->in_rows = R >= 12 ? 2 : 1;
		u->in_top = R - u->in_rows;
		u->sep_row = u->in_top - 1;
		u->out_top = 1;
		u->out_bottom = u->sep_row - 1;
		u->out_rows = u->out_bottom - u->out_top + 1;
		u->full_redraw = true;
		u->drawn_bottom = u->sb.last;
	}
}

int ui_server_width(const struct ui *u)
{
	int w = (int)u->t->cols - (int)u->width_margin;

	return w < 20 ? 20 : (w > 250 ? 250 : w);
}

int ui_server_rows(const struct ui *u)
{
	int r = u->grid ? u->out_rows : (int)u->t->rows;

	return r < 20 ? 20 : (r > 250 ? 250 : r);
}

void ui_set_autosize(struct ui *u, bool on, uint16_t width_margin)
{
	u->autosize = on;
	u->width_margin = width_margin;
}

void ui_set_status(struct ui *u, const char *state, const char *host, const char *info)
{
	if (state) {
		copy_str(u->state, sizeof(u->state), state);
	}
	if (host) {
		copy_str(u->host, sizeof(u->host), host);
	}
	if (info) {
		copy_str(u->info, sizeof(u->info), info);
	}
	mark_status(u);
}

void ui_set_traffic(struct ui *u, uint32_t tx_bytes, uint32_t rx_bytes, bool tx_on, bool rx_on)
{
	if (u->tx_bytes == tx_bytes && u->rx_bytes == rx_bytes && u->tx_on == tx_on &&
	    u->rx_on == rx_on) {
		return;
	}
	u->tx_bytes = tx_bytes;
	u->rx_bytes = rx_bytes;
	u->tx_on = tx_on;
	u->rx_on = rx_on;
	mark_status(u);
}

void ui_set_server_echo(struct ui *u, bool on)
{
	u->server_echo = on;
}

void ui_connected(struct ui *u, bool on)
{
	u->connected = on;
	u->busy = on; /* until the first prompt */
	u->autosize_pending = on && u->autosize;
	u->suppress = 0;
	u->suppress_bytes = 0;
	u->slen = 0;
	u->sline[0] = 0;
	u->server_echo = false;
	if (on) {
		u->session[0] = 0;
	}
	mark_status(u);
}

void ui_msg(struct ui *u, const char *text)
{
	if (u->grid) {
		if (u->sb.col != 0) {
			grid_emit(u, "\r\n", 2);
		}
		grid_emit(u, "[", 1);
		grid_emit(u, text, strlen(text));
		grid_emit(u, "]\r\n", 3);
	} else {
		stream_erase(u);
		if (!u->stream_bol) {
			sw(u, "\r\n", 2);
		}
		sw(u, "[", 1);
		sw(u, text, strlen(text));
		sw(u, "]\r\n", 3);
		u->stream_bol = true;
		stream_sync(u);
	}
}

void ui_clear(struct ui *u)
{
	if (u->grid) {
		sb_clear(&u->sb);
		u->view = u->view_new = 0;
		u->full_redraw = true;
	} else {
		ui_msg(u, "clear");
	}
}

void ui_redraw(struct ui *u)
{
	if (u->grid) {
		u->full_redraw = true;
	} else {
		u->shown_len = u->shown_cur = 0;
		sw(u, "\r\n", 2);
		u->stream_bol = true;
		stream_sync(u);
	}
}

/* --------------------------------------------------- server data path --- */

static bool sline_is_prompt(const struct ui *u)
{
	return u->slen == 2 && u->sline[0] == '>' && u->sline[1] == ' ';
}

static void take_token(char *dst, size_t sz, const char *s)
{
	size_t n = 0;

	while (s[n] && s[n] != ' ' && n + 1 < sz) {
		n++;
	}
	memcpy(dst, s, n);
	dst[n] = 0;
}

static void parse_line(struct ui *u)
{
	const char *l = u->sline;

	if (l[0] == '>' && l[1] == ' ') {
		l += 2; /* output that directly followed a prompt */
	}
	if (strncmp(l, "session : ", 10) == 0) {
		if (strcmp(l + 10, "(new)") == 0) {
			u->session[0] = 0;
		} else {
			take_token(u->session, sizeof(u->session), l + 10);
		}
		mark_status(u);
	} else if (strncmp(l, "Resumed ", 8) == 0) {
		take_token(u->session, sizeof(u->session), l + 8);
		mark_status(u);
	} else if (strcmp(l, "Next prompt starts a new session.") == 0 ||
		   strstr(l, "(new session on next prompt)")) {
		u->session[0] = 0;
		mark_status(u);
	}
}

static void track(struct ui *u, char c)
{
	if (c == '\n') {
		u->sline[u->slen] = 0;
		parse_line(u);
		u->slen = 0;
	} else if (c == '\b') {
		if (u->slen) {
			u->slen--;
		}
	} else if (c >= 0x20 && c < 0x7f && u->slen + 1 < UI_SLINE_LEN) {
		u->sline[u->slen++] = c;
	}
	u->sline[u->slen] = 0;
}

static void send_str(struct ui *u, const char *s)
{
	if (u->cb.send) {
		u->cb.send(u->cb.ctx, (const uint8_t *)s, strlen(s));
	}
}

static void prompt_seen(struct ui *u)
{
	if (u->suppress) {
		return;
	}
	u->busy = false;
	mark_status(u);
	if (u->autosize_pending) {
		char cmd[48];

		u->autosize_pending = false;
		snprintf(cmd, sizeof(cmd), "/width %d\r\n/rows %d\r\n", ui_server_width(u),
			 ui_server_rows(u));
		/* Arm the reply filter before sending: a synchronous server
		 * (the built-in fake) answers from inside send_str().
		 */
		u->suppress = 2;
		u->suppress_bytes = 0;
		u->busy = true;
		send_str(u, cmd);
	}
}

void ui_server_data(struct ui *u, const char *d, size_t n)
{
	char buf[64];
	size_t bl = 0;
	bool erased = false;

	for (size_t i = 0; i < n; i++) {
		char c = d[i];

		track(u, c);
		if (u->suppress) {
			if (sline_is_prompt(u)) {
				u->suppress--;
			} else if (++u->suppress_bytes > 1024) {
				u->suppress = 0; /* unexpected reply: stop hiding */
			}
			continue;
		}
		if (u->grid) {
			buf[bl++] = c;
			if (bl == sizeof(buf)) {
				grid_emit(u, buf, bl);
				bl = 0;
			}
		} else {
			if (!erased) {
				stream_erase(u);
				erased = true;
			}
			buf[bl++] = c;
			u->stream_bol = (c == '\n');
			if (bl == sizeof(buf)) {
				sw(u, buf, bl);
				bl = 0;
			}
		}
	}
	if (u->grid) {
		grid_emit(u, buf, bl);
		if (u->sb.bell) {
			u->sb.bell = false;
			if (u->t->ops->bell) {
				u->t->ops->bell(u->t);
			}
		}
	} else {
		sw(u, buf, bl);
		if (erased) {
			stream_sync(u);
		}
	}
	if (sline_is_prompt(u)) {
		prompt_seen(u);
	}
}

/* ---------------------------------------------------------------- keys --- */

static bool is_quit(const char *p)
{
	static const char *const q[] = {"/quit", "/exit", "/bye"};

	while (*p == ' ') {
		p++;
	}
	for (unsigned int i = 0; i < 3; i++) {
		size_t l = strlen(q[i]);

		if (strncmp(p, q[i], l) == 0 && (p[l] == 0 || p[l] == ' ')) {
			return true;
		}
	}
	return false;
}

static bool password_prompt(const struct ui *u)
{
	return u->slen >= 9 && strcmp(u->sline + u->slen - 9, "assword: ") == 0;
}

static const char *const help_lines[] = {
	"maccon keys: Return send | Ctrl-C or Cmd-. cancel | Up/Down history",
	"  PgUp/PgDn or Shift-Up/Down page | Cmd/Ctrl-Up/Down line | Cmd-End live",
	"  Cmd-R reconnect | Cmd-K disconnect | Cmd-Q quit | Ctrl-L redraw | Esc/Ctrl-U clear",
	"local: :connect [host[:port]] :disconnect :clear :ip :about :help",
	"       ::text sends ':text'; /commands go to macterm (/help)",
};

static void local_command(struct ui *u, const char *cmd)
{
	if (strcmp(cmd, "clear") == 0) {
		ui_clear(u);
	} else if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
		for (unsigned int i = 0; i < sizeof(help_lines) / sizeof(help_lines[0]); i++) {
			ui_msg(u, help_lines[i]);
		}
		if (u->cb.local_cmd) {
			u->cb.local_cmd(u->cb.ctx, cmd); /* app may add lines */
		}
	} else if (u->cb.local_cmd) {
		u->cb.local_cmd(u->cb.ctx, cmd);
	}
}

static void submit(struct ui *u)
{
	const char *line = u->le.buf;
	bool secret = password_prompt(u);

	if (!u->grid && !u->server_echo) {
		stream_commit_line(u);
	}
	if (line[0] == ':' && line[1] != ':') {
		char cmd[96];

		copy_str(cmd, sizeof(cmd), line + 1);
		le_commit(&u->le);
		mark_input(u);
		local_command(u, cmd);
		return;
	}
	if (line[0] == ':') {
		line++; /* "::x" sends ":x" */
	}
	if (!u->connected) {
		ui_msg(u, "not connected - Cmd-R or :connect");
		le_commit(&u->le);
		mark_input(u);
		return;
	}
	if (u->grid && !u->server_echo) {
		if (secret) {
			grid_emit(u, "****", 4);
		} else {
			grid_emit(u, line, strlen(line));
		}
		grid_emit(u, "\r\n", 2);
	}
	if (u->cb.send) {
		u->cb.send(u->cb.ctx, (const uint8_t *)line, strlen(line));
		u->cb.send(u->cb.ctx, (const uint8_t *)"\r\n", 2);
	}
	/* The local echo is not server output; the server line restarts. */
	u->slen = 0;
	u->sline[0] = 0;
	u->busy = true;
	if (is_quit(line) && u->cb.action) {
		u->cb.action(u->cb.ctx, UI_ACT_QUIT_SENT);
	}
	if (secret) {
		le_clear(&u->le);
	} else {
		le_commit(&u->le);
	}
	ui_scroll_live(u);
	mark_input(u);
	mark_status(u);
}

void ui_key(struct ui *u, struct mc_key k)
{
	uint16_t c = k.code;
	uint8_t m = k.mods;
	enum le_result r;

	/* cancel */
	if (c == MC_CTRL('C') || (c == '.' && (m & MC_MOD_CMD))) {
		if (u->connected && u->cb.send) {
			uint8_t b = TN_CANCEL_BYTE;

			u->cb.send(u->cb.ctx, &b, 1);
		}
		if (!u->grid && !u->server_echo) {
			stream_erase(u);
		}
		le_clear(&u->le);
		u->le.hpos = -1;
		ui_scroll_live(u);
		mark_input(u);
		return;
	}
	/* scrollback */
	if (c == MC_KEY_PGUP || c == MC_KEY_PGDN) {
		int page = u->out_rows > 2 ? u->out_rows - 1 : 1;

		ui_scroll(u, c == MC_KEY_PGUP ? page : -page);
		return;
	}
	if ((c == MC_KEY_UP || c == MC_KEY_DOWN) && m) {
		int step = (m & MC_MOD_SHIFT) ? (u->out_rows > 2 ? u->out_rows - 1 : 1) : 1;

		ui_scroll(u, c == MC_KEY_UP ? step : -step);
		return;
	}
	if ((c == MC_KEY_HOME || c == MC_KEY_END) && (m & (MC_MOD_CMD | MC_MOD_CTRL))) {
		if (c == MC_KEY_HOME) {
			ui_scroll(u, (int)max_view(u));
		} else {
			ui_scroll_live(u);
		}
		return;
	}
	/* commands */
	if (m & MC_MOD_CMD) {
		switch (c) {
		case 'r':
			if (u->cb.action) {
				u->cb.action(u->cb.ctx, UI_ACT_RECONNECT);
			}
			break;
		case 'k':
			if (u->cb.action) {
				u->cb.action(u->cb.ctx, UI_ACT_DISCONNECT);
			}
			break;
		case 'l':
			ui_redraw(u);
			break;
		case 'q':
			if (u->cb.action) {
				u->cb.action(u->cb.ctx, UI_ACT_EXIT);
			}
			break;
		default:
			break;
		}
		return;
	}
	if (c == MC_CTRL('L')) {
		ui_redraw(u);
		return;
	}
	r = le_key(&u->le, k);
	if (r == LE_CHANGED) {
		if (u->grid) {
			mark_input(u);
		} else {
			stream_sync(u);
		}
	} else if (r == LE_SUBMIT) {
		submit(u);
	}
}

/* --------------------------------------------------------------- paint --- */

/* 1234 -> "1234", 56789 -> "55K", 3456789 -> "3.2M" */
static void fmt_bytes(char *out, size_t len, uint32_t b)
{
	if (b < 10000U) {
		snprintf(out, len, "%lu", (unsigned long)b);
	} else if (b < 10U * 1024U * 1024U) {
		snprintf(out, len, "%luK", (unsigned long)(b / 1024U));
	} else {
		snprintf(out, len, "%lu.%luM", (unsigned long)(b >> 20),
			 (unsigned long)(((b & 0xfffffU) * 10U) >> 20));
	}
}

static void compose_status(struct ui *u, char *row, int C)
{
	char left[160], right[48];
	int ll, rl = 0;

	ll = snprintf(left, sizeof(left), " maccon | %s | %s%s%s | %s%s%s", u->host[0] ? u->host : "-",
		      u->state, u->info[0] ? " " : "", u->info,
		      u->connected ? (u->busy ? "busy" : "ready") : "-",
		      u->session[0] ? " | " : "", u->session);
	if (u->view > 0) {
		rl = snprintf(right, sizeof(right), "SCROLLED -%lu (%lu new) ",
			      (unsigned long)u->view, (unsigned long)u->view_new);
	} else if (u->connected) {
		char tx[12], rx[12];

		fmt_bytes(tx, sizeof(tx), u->tx_bytes);
		fmt_bytes(rx, sizeof(rx), u->rx_bytes);
		rl = snprintf(right, sizeof(right), "%s %s tx %s rx %s ",
			      u->tx_on ? "[TX]" : "    ", u->rx_on ? "[RX]" : "    ", tx, rx);
	}
	if (ll < 0) {
		ll = 0;
	}
	if (ll > (int)sizeof(left) - 1) {
		ll = (int)sizeof(left) - 1;
	}
	if (rl < 0 || rl > (int)sizeof(right) - 1) {
		rl = 0;
	}
	memset(row, ' ', (size_t)C);
	memcpy(row, left, (size_t)(ll < C ? ll : C));
	if (rl > 0 && rl < C) {
		memcpy(row + C - rl, right, (size_t)rl);
	}
}

static void compose_input(struct ui *u, char *area, int C, int *crow, int *ccol)
{
	int cells = u->in_rows * C;
	int cap = cells - 3; /* "> " + room for the cursor after the last char */
	uint16_t len = u->le.len, cur = u->le.cur;
	int p, n;

	if ((int)len < u->hscroll + cap) {
		u->hscroll = (uint16_t)(len > cap ? len - cap : 0);
	}
	if (cur < u->hscroll) {
		u->hscroll = cur;
	}
	if ((int)cur - u->hscroll > cap) {
		u->hscroll = (uint16_t)(cur - cap);
	}
	memset(area, ' ', (size_t)cells);
	area[0] = u->hscroll ? '<' : '>';
	n = len - u->hscroll;
	if (n > cells - 2) {
		n = cells - 2;
	}
	memcpy(area + 2, u->le.buf + u->hscroll, (size_t)n);
	p = 2 + cur - u->hscroll;
	if (p >= cells) {
		p = cells - 1;
	}
	*crow = u->in_top + p / C;
	*ccol = p % C;
}

static void paint_row(struct ui *u, int r, const char *want, uint8_t attr)
{
	struct term *t = u->t;
	int C = t->cols;
	char *have = u->shadow + (size_t)r * (size_t)C;
	int first = 0, last = C - 1, wl = C - 1;

	if (u->rattr[r] != attr) {
		t->ops->clear_eol(t, r, 0, attr);
		memset(have, ' ', (size_t)C);
		u->rattr[r] = attr;
	}
	while (first < C && have[first] == want[first]) {
		first++;
	}
	if (first == C) {
		return;
	}
	while (last > first && have[last] == want[last]) {
		last--;
	}
	while (wl >= first && want[wl] == ' ') {
		wl--;
	}
	if (wl >= first) {
		int e = last < wl ? last : wl;

		t->ops->put(t, r, first, want + first, e - first + 1, attr);
	}
	if (last > wl) {
		/* the rest of the span is blank in `want` */
		t->ops->clear_eol(t, r, wl + 1 > first ? wl + 1 : first, attr);
		memset(have + (wl + 1 > first ? wl + 1 : first), ' ',
		       (size_t)(C - (wl + 1 > first ? wl + 1 : first)));
	}
	memcpy(have + first, want + first, (size_t)(last - first + 1));
}

void ui_flush(struct ui *u)
{
	struct term *t = u->t;
	int C = t->cols;
	char row[MAX_GRID_COLS * 2];
	uint32_t bottom;
	int crow, ccol;

	if (!u->grid) {
		if (t->ops->flush) {
			t->ops->flush(t);
		}
		return;
	}
	bottom = u->sb.last - u->view;
	if (!u->full_redraw && u->dirty_rows == 0 && u->sb.dirty_line == SB_CLEAN &&
	    bottom == u->drawn_bottom) {
		return; /* nothing to do */
	}
	if (u->full_redraw) {
		for (int r = 0; r < t->rows; r++) {
			t->ops->clear_eol(t, r, 0, TERM_ATTR_NORMAL);
			u->rattr[r] = TERM_ATTR_NORMAL;
		}
		memset(u->shadow, ' ', (size_t)t->rows * (size_t)C);
		u->dirty_rows = ~(uint64_t)0;
		u->drawn_bottom = bottom;
		u->full_redraw = false;
		if ((t->caps & TERM_CAP_RULE) && t->ops->rule) {
			t->ops->rule(t, u->sep_row);
		}
	} else if (bottom != u->drawn_bottom) {
		int32_t delta = (int32_t)(bottom - u->drawn_bottom);

		if (delta >= u->out_rows || -delta >= u->out_rows) {
			mark_rows(u, u->out_top, u->out_bottom);
		} else {
			size_t rs = (size_t)C;
			char *top = u->shadow + (size_t)u->out_top * rs;
			int keep = u->out_rows - (delta > 0 ? delta : -delta);

			t->ops->scroll(t, u->out_top, u->out_bottom, delta);
			if (delta > 0) {
				memmove(top, top + (size_t)delta * rs, (size_t)keep * rs);
				memset(top + (size_t)keep * rs, ' ', (size_t)delta * rs);
				mark_rows(u, u->out_bottom - delta + 1, u->out_bottom);
			} else {
				memmove(top + (size_t)(-delta) * rs, top, (size_t)keep * rs);
				memset(top, ' ', (size_t)(-delta) * rs);
				mark_rows(u, u->out_top, u->out_top - delta - 1);
			}
		}
		u->drawn_bottom = bottom;
	}
	if (u->sb.dirty_line != SB_CLEAN) {
		for (int r = u->out_top; r <= u->out_bottom; r++) {
			uint32_t back = (uint32_t)(u->out_bottom - r);

			if (back <= bottom && bottom - back >= u->sb.dirty_line) {
				mark_row(u, r);
			}
		}
		sb_clean(&u->sb);
	}

	if (u->dirty_rows & 1u) {
		compose_status(u, row, C);
		paint_row(u, 0, row, TERM_ATTR_INVERSE);
	}
	for (int r = u->out_top; r <= u->out_bottom; r++) {
		if (u->dirty_rows & ((uint64_t)1 << r)) {
			uint32_t back = (uint32_t)(u->out_bottom - r);
			int len = 0;
			const char *s = back <= bottom ? sb_line(&u->sb, bottom - back, &len) : NULL;

			memset(row, ' ', (size_t)C);
			if (s) {
				memcpy(row, s, (size_t)(len < C ? len : C));
			}
			paint_row(u, r, row, TERM_ATTR_NORMAL);
		}
	}
	if ((u->dirty_rows & ((uint64_t)1 << u->sep_row)) &&
	    !((t->caps & TERM_CAP_RULE) && t->ops->rule)) {
		memset(row, '-', (size_t)C);
		paint_row(u, u->sep_row, row, TERM_ATTR_NORMAL);
	}
	compose_input(u, row, C, &crow, &ccol);
	for (int i = 0; i < u->in_rows; i++) {
		if (u->dirty_rows & ((uint64_t)1 << (u->in_top + i))) {
			paint_row(u, u->in_top + i, row + i * C, TERM_ATTR_NORMAL);
		}
	}
	u->dirty_rows = 0;
	if (t->ops->cursor) {
		t->ops->cursor(t, crow, ccol, true);
	}
	if (t->ops->flush) {
		t->ops->flush(t);
	}
}
