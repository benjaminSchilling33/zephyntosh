/*
 * zweb runtime: shell command `zweb`, the connection to zwebproxy, the
 * full-screen pager on the Mac screen and the keys. The screen and the
 * keyboard are taken over like `opencode` and the games do
 * (shell_mac_suspend(true) ... shell_mac_suspend(false)); ADB keys come
 * translated and auto-repeated from maccon's input backend
 * (maccon_kbd_redirect()).
 *
 * One thread, one TCP connection, one request at a time. A new request
 * while one is loading drops the connection and reconnects (the proxy
 * keeps the session: history cache, forms, cookies).
 *
 * Screen: row 0 status bar (inverse), rows 1..32 page text, row 33 URL,
 * messages and prompts.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/net_if.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>

#include <mac/mactext.h>
#include <mac/shell_mac.h>
#include <mac/web.h>
#include <maccon/keys.h>
#include <maccon/lineedit.h>
#include <maccon/maccon.h>

#define TEXT_TOP   1
#define TEXT_ROWS  (MT_ROWS - 2)
#define BOTTOM_ROW (MT_ROWS - 1)
#define PAGE_COLS  (MT_COLS - 1) /* width the proxy wraps to */
#define REQ_MAX    (WEB_URL_MAX + 48)
#define STATUS_MS  250

/* ------------------------------------------------------------ state --- */

static char page_buf[CONFIG_MAC_WEB_PAGE_BUF];
static uint32_t page_off[CONFIG_MAC_WEB_MAX_LINES];
static struct web_page pg;
static struct web_rx rx;
static bool pg_ready; /* pg/rx initialised */
static char session_id[WEB_SID_MAX]; /* from the proxy's OK; kept across runs */

K_MSGQ_DEFINE(web_keyq, sizeof(struct mc_key), 32, 2);

static void key_sink(struct mc_key k)
{
	(void)k_msgq_put(&web_keyq, &k, K_NO_WAIT);
}

static char proxy_host[64] = CONFIG_MAC_WEB_PROXY_HOST;
static uint16_t proxy_port = CONFIG_MAC_WEB_PROXY_PORT;

/* resolved proxy address (IPv4 literal or DNS), cached until the proxy changes */
static struct net_in_addr proxy_addr;
static bool proxy_addr_ok;

enum cst { C_DOWN, C_WAITIP, C_RESOLVING, C_CONNECTING, C_UP, C_RETRY };

static struct {
	enum cst st;
	int fd;
	int64_t deadline;    /* WAITIP/RESOLVING/CONNECTING timeout, RETRY end */
	int64_t last_rx;     /* last bytes received (response timeout) */
	uint32_t rx_bytes;   /* this response */
	bool ever_up;        /* a connection to this proxy worked this session */
} cn = {.fd = -1};

/*
 * R_RESUME: the connection dropped while a page was arriving; the page is
 * asked for again (PAGE <pid>) and replaces the current history entry.
 */
enum rkind { R_NAV, R_BACK, R_RELOAD, R_OTHER, R_RESUME };

#define MAX_RETRIES 4

static struct {
	char line[REQ_MAX];
	enum rkind kind;
	bool pending;    /* to be sent when connected */
	bool busy;       /* sent, response not complete */
	bool got_any;    /* some response bytes arrived */
	bool started;    /* the page header of the response arrived */
	bool fallback;   /* a PAGE/RELOAD fallback GET was already tried */
	uint8_t retries; /* automatic re-sends of this request */
	int64_t t0;
} rq;

#ifdef CONFIG_DNS_RESOLVER
#include <zephyr/net/dns_resolve.h>
/* DNS answer, written by the resolver's thread */
static struct {
	uint16_t id;
	uint8_t gen;            /* matches dns_gen: answer still wanted */
	volatile int8_t done;   /* 0 pending, 1 ok, -1 failed */
	struct net_in_addr addr;
} dns_q;
static uint8_t dns_gen;
#endif

struct hent {
	uint32_t pid;
	uint16_t top;
	char url[WEB_URL_MAX];
};

static struct hent hist[CONFIG_MAC_WEB_HISTORY];
static int hist_n;

/* view */
static uint16_t top;          /* first page line on screen */
static uint16_t drawn;        /* page lines available at the last body draw */
static int find_line = -1, find_col, find_len;
static char find_text[64];
static char msg[MT_COLS + 1];
static bool quit;
static bool dirty_status, dirty_body, dirty_bottom;
static int64_t status_at;

/* prompt */
enum pkind { P_NONE, P_GO, P_SEARCH, P_FIND, P_LINK, P_FIELD, P_INFO };
static enum pkind prompt;
static char prompt_label[MT_COLS + 1];
static struct le le;
static char le_buf[WEB_URL_MAX], le_stash[WEB_URL_MAX], le_hpool[1536];
static uint32_t field_pid;
static uint16_t field_n;

/* Exported for tests in the emulator (read from memory by symbol). */
struct zweb_stats {
	uint32_t pages;      /* pages received completely */
	uint32_t last_ms;    /* request -> last line of the last page */
	uint32_t last_bytes; /* body bytes of the last page */
	uint32_t pid;        /* page on screen */
	uint16_t top, nlines, total;
	uint8_t busy, prompt;
} zweb_stats;

static void set_msg(const char *m)
{
	(void)web_sanitize(msg, sizeof(msg), m);
	dirty_bottom = true;
}

/* ------------------------------------------------------------ drawing --- */

static uint16_t max_top(void)
{
	uint16_t n = pg.complete ? pg.nlines : MAX(pg.nlines, pg.total_lines);

	return n > TEXT_ROWS ? (uint16_t)(n - TEXT_ROWS) : 0;
}

/*
 * Draw page row r. fresh: the screen row is known to be blank (cleared or
 * scrolled in), so only non-blank cells are drawn. mactext draws glyph by
 * glyph while clearing is a block fill: skipping blanks makes a full page
 * several times faster on the 68000.
 */
static void draw_row(int r, bool fresh)
{
	uint32_t idx = (uint32_t)top + (uint32_t)r;
	const char *l = idx < pg.nlines ? web_page_line(&pg, (uint16_t)idx) : "";
	bool heading = l[0] == WEB_HEADING;
	uint8_t attr = heading ? MT_ATTR_INVERSE : MT_ATTR_NORMAL;
	int row = TEXT_TOP + r;
	int n = 0;

	if (heading) {
		l++;
	}
	if (!fresh) {
		mt_clear_rows(row, row);
	}
	for (; l[n] && n < MT_COLS; n++) {
		if (l[n] != ' ' || heading) {
			mt_put_cell(row, n, l[n], attr);
		}
	}
	if ((int)idx == find_line && find_col < n) {
		int e = MIN(find_col + find_len, n);

		for (int c = find_col; c < e; c++) {
			mt_put_cell(row, c, l[c], heading ? MT_ATTR_NORMAL : MT_ATTR_INVERSE);
		}
	}
}

static void draw_body(void)
{
	mt_clear_rows(TEXT_TOP, TEXT_TOP + TEXT_ROWS - 1);
	for (int r = 0; r < TEXT_ROWS; r++) {
		draw_row(r, true);
	}
	drawn = pg.nlines;
	dirty_body = false;
}

/* new lines arrived: draw the ones that are on screen and not drawn yet
 * (the rows below the received lines are still blank)
 */
static void draw_new_lines(void)
{
	uint32_t from = MAX((uint32_t)drawn, (uint32_t)top);
	uint32_t to = MIN((uint32_t)pg.nlines, (uint32_t)top + TEXT_ROWS);

	for (uint32_t i = from; i < to; i++) {
		draw_row((int)(i - top), true);
	}
	drawn = pg.nlines;
}

/* Set a whole row to s (padded with blanks), drawing only changed cells. */
static void put_row_diff(int row, const char *s, uint8_t attr)
{
	for (int c = 0; c < MT_COLS; c++) {
		char ch = *s ? *s++ : ' ';
		uint8_t a;

		if (mt_get_cell(row, c, &a) != ch || a != attr) {
			mt_put_cell(row, c, ch, attr);
		}
	}
}

static void draw_status(void)
{
	char bar[MT_COLS + 1], info[40], title[MT_COLS + 1];
	int64_t now = k_uptime_get();
	int il, tl;

	info[0] = '\0';
	if (cn.st == C_WAITIP) {
		snprintf(info, sizeof(info), "waiting for IPv4");
	} else if (cn.st == C_RESOLVING) {
		snprintf(info, sizeof(info), "resolving %.24s", proxy_host);
	} else if (cn.st == C_RETRY) {
		snprintf(info, sizeof(info), "retry in %us",
			 (unsigned)((cn.deadline - now + 999) / 1000));
	} else if (cn.st == C_CONNECTING) {
		snprintf(info, sizeof(info), "connecting %.24s", proxy_host);
	} else if (rq.busy && web_rx_in_page(&rx) && pg.total_bytes > 0) {
		snprintf(info, sizeof(info), "loading %u/%u KB", (unsigned)(pg.rx_bytes / 1024u),
			 (unsigned)((pg.total_bytes + 1023u) / 1024u));
	} else if (rq.busy) {
		snprintf(info, sizeof(info), "loading... %us",
			 (unsigned)((now - rq.t0) / 1000));
	} else if (pg.nlines > 0) {
		uint32_t last = MIN((uint32_t)top + TEXT_ROWS, (uint32_t)pg.nlines);
		uint32_t pct = pg.nlines > TEXT_ROWS ? last * 100u / pg.nlines : 100u;

		snprintf(info, sizeof(info), "%s%u-%u/%u %u%%",
			 pg.complete && !pg.overflow ? "" : "partial ", (unsigned)top + 1u,
			 (unsigned)last, (unsigned)pg.nlines, (unsigned)pct);
	}
	(void)web_sanitize(title, sizeof(title), pg.title[0] ? pg.title : "zweb");
	il = (int)strlen(info);
	memset(bar, ' ', MT_COLS);
	bar[MT_COLS] = '\0';
	memcpy(bar + 1, "zweb |", 6);
	tl = (int)strlen(title);
	tl = MIN(tl, MT_COLS - 8 - il - 3);
	if (tl > 0) {
		memcpy(bar + 8, title, (size_t)tl);
	}
	memcpy(bar + MT_COLS - 1 - il, info, (size_t)il);
	put_row_diff(0, bar, MT_ATTR_INVERSE);
	dirty_status = false;
	status_at = now;
}

static const char hints[] =
	"Spc/B page  12+Ret link  H back  G url  S search  / find  R reload  ? keys  Q quit";

static void draw_bottom(void)
{
	char buf[MT_COLS + 1];
	const char *s;

	mt_cursor_show(false);
	if (prompt != P_NONE) {
		int ll = (int)strlen(prompt_label);
		int avail = MT_COLS - ll - 1;
		int start = le.cur > avail ? le.cur - avail : 0;
		int n = MAX(MIN((int)le.len - start, avail), 0);

		memcpy(buf, prompt_label, (size_t)ll);
		memcpy(buf + ll, le.buf + start, (size_t)n);
		buf[ll + n] = '\0';
		put_row_diff(BOTTOM_ROW, buf, MT_ATTR_NORMAL);
		mt_goto(BOTTOM_ROW, ll + le.cur - start);
		mt_cursor_show(true);
		dirty_bottom = false;
		return;
	}
	s = msg[0] ? msg : hints;
	(void)web_sanitize(buf, sizeof(buf), s);
	put_row_diff(BOTTOM_ROW, buf, MT_ATTR_NORMAL);
	dirty_bottom = false;
}

static void redraw_all(void)
{
	mt_clear();
	draw_status();
	draw_body();
	draw_bottom();
}

static void update_stats(void)
{
	zweb_stats.pid = pg.pid;
	zweb_stats.top = top;
	zweb_stats.nlines = pg.nlines;
	zweb_stats.total = pg.total_lines;
	zweb_stats.busy = rq.busy || rq.pending;
	zweb_stats.prompt = (uint8_t)prompt;
}

/* --------------------------------------------------------- scrolling --- */

static void scroll_to(int t)
{
	int mt = max_top();
	int old = top;

	t = CLAMP(t, 0, mt);
	if (t == old) {
		return;
	}
	top = (uint16_t)t;
	if (t == old + 1) {
		mt_scroll(TEXT_TOP, TEXT_TOP + TEXT_ROWS - 1, 1);
		draw_row(TEXT_ROWS - 1, true);
	} else if (t == old - 1) {
		mt_scroll(TEXT_TOP, TEXT_TOP + TEXT_ROWS - 1, -1);
		draw_row(0, true);
	} else {
		draw_body();
	}
	dirty_status = true;
}

/* -------------------------------------------------------- connection --- */

static bool have_ipv4(void)
{
#ifdef CONFIG_NET_IPV4
	struct net_if *iface = net_if_get_default();

	return iface && net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED) != NULL;
#else
	return false;
#endif
}

static void conn_close(void)
{
	if (cn.fd >= 0) {
		zsock_close(cn.fd);
	}
	cn.fd = -1;
	cn.st = C_DOWN;
	/* a page that was being received stays as far as it came */
	web_rx_init(&rx);
	dirty_status = true;
}

static void dns_cancel(void)
{
#ifdef CONFIG_DNS_RESOLVER
	if (cn.st == C_RESOLVING) {
		dns_gen++; /* a late answer is ignored */
		(void)dns_cancel_addr_info(dns_q.id);
	}
#endif
}

static void conn_start(void);

/*
 * The connection failed or dropped. A request that was not answered
 * completely is sent again after 1, 2, 4, 8 s (the proxy keeps the session;
 * a page that had started arriving is asked for again with PAGE <pid>).
 * unreachable: no connection could be made at all (connect error/timeout).
 */
static void conn_fail(const char *why, bool unreachable)
{
	char m[160]; /* set_msg() cuts it to the screen width */
	bool want = rq.busy || rq.pending;

	dns_cancel();
	conn_close();
	if (!want) {
		return; /* e.g. the proxy closed an idle connection: quietly */
	}
	if (rq.busy && rq.started && pg.pid != 0 && rq.kind != R_OTHER) {
		/* mid-page: ask for this page again instead of the original request */
		snprintf(rq.line, sizeof(rq.line), "PAGE %u", (unsigned)pg.pid);
		rq.kind = R_RESUME;
		rq.fallback = false;
	}
	rq.busy = false;
	rq.started = false;
	if (rq.retries < MAX_RETRIES) {
		uint32_t delay = 1u << rq.retries;

		rq.retries++;
		rq.pending = true;
		cn.st = C_RETRY;
		cn.deadline = k_uptime_get() + delay * 1000;
		snprintf(m, sizeof(m), "%s - retry %u/%u in %u s (Cmd-. stops)", why,
			 (unsigned)rq.retries, MAX_RETRIES, (unsigned)delay);
		set_msg(m);
		return;
	}
	rq.pending = false;
	if (unreachable && !cn.ever_up) {
		snprintf(m, sizeof(m), "cannot reach proxy %.24s:%u - firewall? see docs/zweb.md (%s)",
			 proxy_host, proxy_port, why);
	} else {
		snprintf(m, sizeof(m), "proxy %.30s:%u: %s - R tries again", proxy_host, proxy_port,
			 why);
	}
	set_msg(m);
}

static bool send_all(const char *s, size_t n)
{
	int64_t end = k_uptime_get() + 10000;

	while (n > 0) {
		ssize_t w = zsock_send(cn.fd, s, n, 0);

		if (w < 0) {
			/* ENOTCONN: the TCP handshake is done, the socket not quite yet */
			if ((errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOTCONN) &&
			    k_uptime_get() < end) {
				struct zsock_pollfd p = {.fd = cn.fd, .events = ZSOCK_POLLOUT};

				if (errno == ENOTCONN) {
					/* sleep: the network thread (lower priority)
					 * finishes the connection
					 */
					k_msleep(20);
				} else {
					(void)zsock_poll(&p, 1, 200);
				}
				continue;
			}
			return false;
		}
		s += w;
		n -= (size_t)w;
	}
	return true;
}

/* Connected: HELLO (first time on this connection) + the pending request
 * in one segment, which saves a round trip on slow links.
 */
static void send_pending(bool hello)
{
	static char out[REQ_MAX + 96];
	int n = 0;

	if (hello) {
		n = snprintf(out, sizeof(out), "HELLO zweb/1 %d %d %u %u %s\n", PAGE_COLS, TEXT_ROWS,
			     (unsigned)sizeof(page_buf), (unsigned)CONFIG_MAC_WEB_MAX_LINES,
			     session_id[0] ? session_id : "-");
	}
	if (rq.pending) {
		n += snprintf(out + n, sizeof(out) - (size_t)n, "%s\n", rq.line);
	}
	if (n == 0) {
		return;
	}
	if (!send_all(out, (size_t)n)) {
		char why[32];

		snprintf(why, sizeof(why), "send error %d", errno);
		conn_fail(why, false);
		return;
	}
	if (rq.pending) {
		rq.pending = false;
		rq.busy = true;
		rq.got_any = false;
		rq.started = false;
		cn.rx_bytes = 0;
		cn.last_rx = k_uptime_get();
	}
	dirty_status = true;
}

static void conn_established(void)
{
	cn.st = C_UP;
	cn.ever_up = true;
	web_rx_init(&rx);
	send_pending(true);
}

#ifdef CONFIG_DNS_RESOLVER
static void dns_cb(enum dns_resolve_status status, struct dns_addrinfo *info, void *user_data)
{
	uint8_t gen = (uint8_t)(uintptr_t)user_data;

	if (gen != dns_gen || dns_q.done != 0) {
		return;
	}
	if (status == DNS_EAI_INPROGRESS && info && info->ai_family == NET_AF_INET) {
		dns_q.addr = net_sin(&info->ai_addr)->sin_addr;
		dns_q.done = 1;
	} else if (status != DNS_EAI_INPROGRESS) {
		dns_q.done = -1; /* ALLDONE without an address, NODATA, FAIL, timeout */
	}
}
#endif

/* Start resolving proxy_host; returns false on an immediate error. */
static bool resolve_start(void)
{
#ifdef CONFIG_DNS_RESOLVER
	int ret;

	dns_gen++;
	dns_q.done = 0;
	dns_q.gen = dns_gen;
	ret = dns_get_addr_info(proxy_host, DNS_QUERY_TYPE_A, &dns_q.id, dns_cb,
				(void *)(uintptr_t)dns_gen, CONFIG_MAC_WEB_DNS_TIMEOUT * 1000);
	if (ret < 0) {
		return false;
	}
	cn.st = C_RESOLVING;
	cn.deadline = k_uptime_get() + (CONFIG_MAC_WEB_DNS_TIMEOUT + 2) * 1000;
	dirty_status = true;
	return true;
#else
	return false;
#endif
}

static void conn_start(void)
{
	struct net_sockaddr_in sa;
	int fd, fl, r;

	if (cn.st != C_DOWN && cn.st != C_WAITIP && cn.st != C_RETRY) {
		return;
	}
	if (!have_ipv4()) {
		if (cn.st != C_WAITIP) {
			cn.st = C_WAITIP;
			cn.deadline = k_uptime_get() + 30000;
		}
		dirty_status = true;
		return;
	}
	if (!proxy_addr_ok) {
		if (zsock_inet_pton(NET_AF_INET, proxy_host, &proxy_addr) == 1) {
			proxy_addr_ok = true; /* IPv4 literal: no DNS needed */
		} else if (resolve_start()) {
			return; /* conn_tick() continues when the answer is there */
		} else {
			char why[64];

			cn.st = C_DOWN;
			snprintf(why, sizeof(why), IS_ENABLED(CONFIG_DNS_RESOLVER)
				 ? "cannot resolve %.30s" : "%.30s: not an IPv4 address (no DNS)",
				 proxy_host);
			rq.retries = MAX_RETRIES; /* retrying will not help */
			conn_fail(why, true);
			return;
		}
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = NET_AF_INET;
	sa.sin_port = net_htons(proxy_port);
	sa.sin_addr = proxy_addr;
	fd = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
	if (fd < 0) {
		cn.st = C_DOWN;
		conn_fail("no socket", false);
		return;
	}
	cn.fd = fd;
	fl = zsock_fcntl(fd, ZVFS_F_GETFL, 0);
	if (fl >= 0) {
		(void)zsock_fcntl(fd, ZVFS_F_SETFL, fl | ZVFS_O_NONBLOCK);
	}
	cn.st = C_CONNECTING;
	cn.deadline = k_uptime_get() + CONFIG_MAC_WEB_CONNECT_TIMEOUT * 1000;
	dirty_status = true;
	draw_status();
	r = zsock_connect(fd, (struct net_sockaddr *)&sa, sizeof(sa));
	if (r == 0) {
		conn_established();
	} else if (errno != EINPROGRESS && errno != EAGAIN) {
		char why[32];

		snprintf(why, sizeof(why), "connect error %d", errno);
		conn_fail(why, true);
	}
}

/* Queue a request line (replaces one that is still loading). */
static void request(enum rkind kind, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(rq.line, sizeof(rq.line), fmt, ap);
	va_end(ap);
	for (char *p = rq.line; *p; p++) {
		if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) {
			*p = ' ';
		}
	}
	if (rq.busy) {
		/* the old response is not wanted any more */
		conn_close();
		rq.busy = false;
	}
	if (cn.st == C_RETRY) {
		cn.st = C_DOWN;
	}
	rq.kind = kind;
	rq.pending = true;
	rq.retries = 0;
	rq.started = false;
	rq.fallback = false;
	rq.t0 = k_uptime_get();
	msg[0] = '\0';
	dirty_bottom = true;
	if (cn.st == C_UP) {
		send_pending(false);
	} else {
		conn_start();
	}
}

static void stop_loading(void)
{
	if (rq.busy || rq.pending || cn.st == C_CONNECTING || cn.st == C_WAITIP ||
	    cn.st == C_RESOLVING || cn.st == C_RETRY) {
		dns_cancel();
		conn_close();
		rq.busy = rq.pending = false;
		set_msg("stopped");
	}
}

/* ------------------------------------------------------------ events --- */

static void hist_push(void)
{
	if (hist_n == CONFIG_MAC_WEB_HISTORY) {
		memmove(&hist[0], &hist[1], sizeof(hist[0]) * (CONFIG_MAC_WEB_HISTORY - 1));
		hist_n--;
	}
	hist_n++;
}

static void on_page_start(void)
{
	struct hent *h;

	rq.started = true;
	if (hist_n > 0) {
		hist[hist_n - 1].top = top;
	}
	switch (rq.kind) {
	case R_BACK:
		if (hist_n >= 2) {
			hist_n--;
		}
		h = &hist[hist_n - 1];
		top = h->top;
		break;
	case R_RELOAD:
	case R_RESUME: /* the same page again: keep where the user is */
		if (hist_n == 0) {
			hist_push();
		}
		h = &hist[hist_n - 1];
		top = h->top;
		break;
	default:
		hist_push();
		h = &hist[hist_n - 1];
		top = 0;
		break;
	}
	h->pid = pg.pid;
	h->top = top;
	strncpy(h->url, pg.url, sizeof(h->url) - 1);
	h->url[sizeof(h->url) - 1] = '\0';
	find_line = -1;
	drawn = 0;
	top = MIN(top, max_top());
	mt_clear_rows(TEXT_TOP, TEXT_TOP + TEXT_ROWS - 1);
	dirty_status = true;
	dirty_bottom = true;
}

static void on_page_done(void)
{
	uint32_t ms = (uint32_t)(k_uptime_get() - rq.t0);

	rq.busy = false;
	top = MIN(top, max_top());
	zweb_stats.pages++;
	zweb_stats.last_ms = ms;
	zweb_stats.last_bytes = pg.rx_bytes;
	printk("zweb: page %u: %u lines, %u links, %u bytes in %u ms%s\n", (unsigned)pg.pid,
	       (unsigned)pg.nlines, (unsigned)pg.nlinks, (unsigned)pg.rx_bytes, (unsigned)ms,
	       pg.overflow ? " (truncated)" : "");
	if (pg.overflow) {
		set_msg("page too long for zweb's buffer: the end is missing");
	}
	dirty_status = true;
	dirty_body = true; /* top may have been clamped */
}

static void open_prompt(enum pkind k, const char *label, const char *init);

static void rx_event(void *ctx, enum web_ev ev)
{
	ARG_UNUSED(ctx);
	switch (ev) {
	case WEB_EV_HELLO:
		strncpy(session_id, rx.sid, sizeof(session_id) - 1);
		session_id[sizeof(session_id) - 1] = '\0';
		break;
	case WEB_EV_PAGE_START:
		on_page_start();
		break;
	case WEB_EV_LINES:
		draw_new_lines();
		break;
	case WEB_EV_PAGE_DONE:
		on_page_done();
		break;
	case WEB_EV_ASK: {
		char label[MT_COLS + 1];

		rq.busy = false;
		field_pid = rx.ask_pid;
		field_n = rx.ask_n;
		snprintf(label, sizeof(label), "[%u] %.50s: ", (unsigned)rx.ask_n, rx.msg);
		open_prompt(P_FIELD, label, rx.value);
		break;
	}
	case WEB_EV_MSG:
		rq.busy = false;
		set_msg(rx.msg);
		break;
	case WEB_EV_ERROR:
		rq.busy = false;
		if ((rq.kind == R_BACK || rq.kind == R_RELOAD || rq.kind == R_RESUME) &&
		    !rq.fallback) {
			/* proxy restarted or page evicted: fetch the URL again */
			int i = rq.kind == R_BACK ? hist_n - 2 : hist_n - 1;

			if (i >= 0 && hist[i].url[0]) {
				enum rkind k = rq.kind;

				request(k, "GET %s", hist[i].url);
				rq.fallback = true;
				break;
			}
		}
		set_msg(rx.msg);
		break;
	default:
		break;
	}
	dirty_status = true;
}

static void conn_readable(void)
{
	static char buf[1024];

	for (int i = 0; i < 4 && cn.fd >= 0; i++) {
		ssize_t n = zsock_recv(cn.fd, buf, sizeof(buf), ZSOCK_MSG_DONTWAIT);

		if (n == 0) {
			conn_fail("connection closed", false);
			return;
		}
		if (n < 0) {
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				char why[32];

				snprintf(why, sizeof(why), "connection error %d", errno);
				conn_fail(why, false);
			}
			return;
		}
		rq.got_any = true;
		cn.last_rx = k_uptime_get();
		cn.rx_bytes += (uint32_t)n;
		web_rx_feed(&rx, &pg, buf, (size_t)n, rx_event, NULL);
		if ((size_t)n < sizeof(buf)) {
			return;
		}
	}
}

static void conn_poll(int ms)
{
	if (cn.fd >= 0 && (cn.st == C_UP || cn.st == C_CONNECTING)) {
		struct zsock_pollfd p = {
			.fd = cn.fd,
			.events = cn.st == C_UP ? ZSOCK_POLLIN : ZSOCK_POLLOUT,
		};
		int r = zsock_poll(&p, 1, ms);

		if (r > 0) {
			if (cn.st == C_CONNECTING && !(p.revents & (ZSOCK_POLLOUT | ZSOCK_POLLERR |
								   ZSOCK_POLLHUP))) {
				return;
			}
			if (cn.st == C_CONNECTING) {
				int err = 0;
				net_socklen_t len = sizeof(err);

				if (zsock_getsockopt(cn.fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_ERROR, &err,
						     &len) < 0) {
					err = errno;
				}
				if (err) {
					char why[32];

					snprintf(why, sizeof(why), "connect error %d", err);
					conn_fail(why, true);
				} else {
					conn_established();
				}
			} else if (p.revents & (ZSOCK_POLLIN | ZSOCK_POLLHUP | ZSOCK_POLLERR)) {
				conn_readable();
			}
		} else if (r < 0) {
			k_msleep(ms);
		}
		return;
	}
	k_msleep(ms);
}

static void conn_tick(int64_t now)
{
	switch (cn.st) {
	case C_WAITIP:
		if (have_ipv4()) {
			cn.st = C_DOWN;
			conn_start();
		} else if (now > cn.deadline) {
			cn.st = C_DOWN;
			rq.retries = MAX_RETRIES;
			conn_fail("no IPv4 address (net iface)", true);
		}
		break;
#ifdef CONFIG_DNS_RESOLVER
	case C_RESOLVING:
		if (dns_q.done > 0) {
			proxy_addr = dns_q.addr;
			proxy_addr_ok = true;
			cn.st = C_DOWN;
			conn_start();
		} else if (dns_q.done < 0 || now > cn.deadline) {
			char why[48];

			snprintf(why, sizeof(why), "cannot resolve %.30s", proxy_host);
			conn_fail(why, true);
		}
		break;
#endif
	case C_CONNECTING:
		if (now > cn.deadline) {
			conn_fail("connect timeout", true);
		}
		break;
	case C_RETRY:
		if (now >= cn.deadline) {
			cn.st = C_DOWN;
			conn_start();
		}
		break;
	case C_UP:
		/* no answer for a long time: the connection is probably dead
		 * (the proxy's own fetch timeout is 20-40 s)
		 */
		if (rq.busy && now - cn.last_rx > CONFIG_MAC_WEB_RESPONSE_TIMEOUT * 1000) {
			conn_fail("no answer", false);
		}
		break;
	default:
		break;
	}
	if ((rq.busy || cn.st != C_UP) && cn.st != C_DOWN && now - status_at >= STATUS_MS) {
		dirty_status = true;
	}
}

/* ------------------------------------------------------------ prompts --- */

static void open_prompt(enum pkind k, const char *label, const char *init)
{
	prompt = k;
	(void)web_sanitize(prompt_label, sizeof(prompt_label), label);
	le_clear(&le);
	if (init && init[0]) {
		le_set(&le, init);
	}
	msg[0] = '\0';
	dirty_bottom = true;
}

static void close_prompt(void)
{
	prompt = P_NONE;
	le_clear(&le);
	mt_cursor_show(false);
	dirty_bottom = true;
}

static void do_find(bool next)
{
	int mcol, line;
	uint16_t from = top;
	int col = 0;

	if (!find_text[0]) {
		set_msg("nothing to find - press / first");
		return;
	}
	if (next && find_line >= 0) {
		from = (uint16_t)find_line;
		col = find_col + 1;
	}
	line = web_page_find(&pg, find_text, from, col, &mcol);
	if (line < 0 && from > 0) {
		line = web_page_find(&pg, find_text, 0, 0, &mcol); /* wrap around */
	}
	if (line < 0) {
		find_line = -1;
		set_msg("not found");
		dirty_body = true;
		return;
	}
	find_line = line;
	find_col = mcol;
	find_len = (int)strlen(find_text);
	if (line < top || line >= top + TEXT_ROWS) {
		top = (uint16_t)MIN(MAX(line - 3, 0), max_top());
	}
	dirty_body = true;
	dirty_status = true;
	{
		char m[48];

		snprintf(m, sizeof(m), "found in line %d (N: next)", line + 1);
		set_msg(m);
	}
}

static void prompt_submit(void)
{
	char text[WEB_URL_MAX];
	enum pkind k = prompt;

	strncpy(text, le.buf, sizeof(text) - 1);
	text[sizeof(text) - 1] = '\0';
	if (k == P_GO || k == P_SEARCH || k == P_FIND) {
		le_commit(&le); /* history (Up/Down in the next prompt) */
	}
	close_prompt();
	switch (k) {
	case P_GO:
		if (text[0]) {
			request(R_NAV, "GET %s", text);
		}
		break;
	case P_SEARCH:
		if (text[0]) {
			request(R_NAV, "SEARCH %s", text);
		}
		break;
	case P_FIND:
		strncpy(find_text, text, sizeof(find_text) - 1);
		find_text[sizeof(find_text) - 1] = '\0';
		find_line = -1;
		do_find(false);
		break;
	case P_LINK:
	case P_INFO: {
		long n = strtol(text, NULL, 10);

		if (n <= 0) {
			break;
		}
		if (pg.pid == 0) {
			set_msg("no page");
		} else {
			request(k == P_LINK ? R_NAV : R_OTHER, "%s %u %ld",
				k == P_LINK ? "LINK" : "INFO", (unsigned)pg.pid, n);
		}
		break;
	}
	case P_FIELD:
		request(R_NAV, "SET %u %u %s", (unsigned)field_pid, (unsigned)field_n, text);
		break;
	default:
		break;
	}
}

static void prompt_key(struct mc_key k)
{
	enum le_result r;

	if ((k.mods & MC_MOD_CMD) && (k.code == '.' || k.code == 'q')) {
		close_prompt();
		return;
	}
	if (k.code == 0x1b && le.len == 0) {
		close_prompt();
		return;
	}
	if (prompt == P_LINK || prompt == P_INFO) {
		/* numbers only */
		if (k.code < 0x80 && k.code >= 0x20 && (k.code < '0' || k.code > '9')) {
			return;
		}
	}
	r = le_key(&le, k);
	if (r == LE_SUBMIT) {
		prompt_submit();
	} else if (r == LE_CHANGED) {
		dirty_bottom = true;
	} else if (r == LE_UNHANDLED && (k.code == 0x08 || k.code == 0x7f) && le.len == 0) {
		close_prompt(); /* Backspace on an empty prompt */
	}
}

/* ---------------------------------------------------------------- keys --- */

static void go_back(void)
{
	if (hist_n < 2) {
		set_msg("no earlier page");
		return;
	}
	hist[hist_n - 1].top = top;
	request(R_BACK, "PAGE %u", (unsigned)hist[hist_n - 2].pid);
}

static void reload(void)
{
	if (hist_n == 0 || pg.pid == 0) {
		request(R_NAV, "GET about:start");
		return;
	}
	hist[hist_n - 1].top = top;
	request(R_RELOAD, "RELOAD %u", (unsigned)pg.pid);
}

static void view_key(struct mc_key k)
{
	uint16_t c = k.code;

	if (k.mods & MC_MOD_CMD) {
		if (c == 'q') {
			quit = true;
		} else if (c == '.') {
			stop_loading();
		}
		return;
	}
	if (msg[0]) {
		msg[0] = '\0';
		dirty_bottom = true;
	}
	if (c >= '1' && c <= '9') {
		char init[2] = {(char)c, 0};

		open_prompt(P_LINK, "Follow link number: ", init);
		return;
	}
	switch (c) {
	case ' ':
	case '\r':
	case MC_KEY_PGDN:
	case 'f':
		scroll_to(top + TEXT_ROWS - 1);
		break;
	case 'b':
	case 'B':
	case MC_KEY_PGUP:
		scroll_to(top - (TEXT_ROWS - 1));
		break;
	case MC_KEY_DOWN:
	case 'j':
		scroll_to(top + 1);
		break;
	case MC_KEY_UP:
	case 'k':
		scroll_to(top - 1);
		break;
	case MC_KEY_HOME:
	case '<':
		scroll_to(0);
		break;
	case MC_KEY_END:
	case '>':
		scroll_to(max_top());
		break;
	case 'h':
	case 'H':
	case 0x08:
	case 0x7f:
	case MC_KEY_LEFT:
		go_back();
		break;
	case 'r':
	case 'R':
		reload();
		break;
	case 'g':
	case 'G':
		if (pg.url[0]) {
			le_set(&le, pg.url); /* Up recalls the current URL */
			le_commit(&le);
		}
		open_prompt(P_GO, "URL (Up: this page): ", NULL);
		break;
	case 's':
	case 'S':
		open_prompt(P_SEARCH, "Search the web: ", NULL);
		break;
	case '/':
		open_prompt(P_FIND, "Find on page: ", NULL);
		break;
	case 'n':
	case 'N':
		do_find(true);
		break;
	case 'i':
	case 'I':
		open_prompt(P_INFO, "Show the URL of link number: ", NULL);
		break;
	case 'u':
	case 'U':
		set_msg(pg.url[0] ? pg.url : "no page");
		break;
	case '?':
		request(R_NAV, "GET about:help");
		break;
	case 'q':
	case 'Q':
	case 0x1b:
		quit = true;
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- main --- */

static void zweb_run(const char *start)
{
	struct mc_key k;

	if (!pg_ready) {
		web_page_init(&pg, page_buf, sizeof(page_buf), page_off, CONFIG_MAC_WEB_MAX_LINES);
		web_rx_init(&rx);
		le_init(&le, le_buf, le_stash, sizeof(le_buf) - 1, le_hpool, sizeof(le_hpool), 16);
		pg_ready = true;
	}
	quit = false;
	prompt = P_NONE;
	msg[0] = '\0';
	memset(&rq, 0, sizeof(rq));
	cn.st = C_DOWN;
	cn.fd = -1;
	cn.ever_up = false;
	rx.st = WEB_RX_IDLE;
	rx.len = 0;
	k_msgq_purge(&web_keyq);
	maccon_kbd_redirect(key_sink);
	mt_console_attach(false);
	mt_cursor_show(false);
	redraw_all();
	if (start) {
		request(R_NAV, "GET %s", start);
	} else if (pg.nlines == 0 || hist_n == 0) {
		request(R_NAV, "GET about:start");
	} else {
		set_msg("zweb: the last page again (R reloads, ? keys)");
	}

	while (!quit) {
		int64_t now;

		conn_poll(20);
		now = k_uptime_get();
		while (!quit && k_msgq_get(&web_keyq, &k, K_NO_WAIT) == 0) {
			if (prompt != P_NONE) {
				prompt_key(k);
			} else {
				view_key(k);
			}
		}
		conn_tick(now);
		/* the cheap rows first: quick feedback while the body redraws */
		if (dirty_bottom) {
			draw_bottom();
		}
		if (dirty_status && (!rq.busy || now - status_at >= STATUS_MS)) {
			draw_status();
		}
		if (dirty_body) {
			draw_body();
			draw_status(); /* position */
		}
		update_stats();
	}
	if (rq.busy || rq.pending) {
		conn_close(); /* the half-received page stays; R reloads it */
		pg.complete = pg.complete || pg.nlines == 0;
	}
	if (cn.fd >= 0) {
		(void)send_all("QUIT\n", 5);
		conn_close();
	}
	rq.busy = rq.pending = false;
	update_stats();
	mt_cursor_show(false);
	maccon_kbd_redirect(NULL);
}

static bool is_proxy_addr(const char *s)
{
	int dots = 0;

	for (const char *p = s; *p && *p != ':'; p++) {
		if (*p == '.') {
			dots++;
		} else if (*p < '0' || *p > '9') {
			return false;
		}
	}
	return dots == 3;
}

static int set_proxy(const struct shell *sh, const char *s)
{
	char tmp[sizeof(proxy_host)];
	char *colon;

	strncpy(tmp, s, sizeof(tmp) - 1);
	tmp[sizeof(tmp) - 1] = '\0';
	colon = strrchr(tmp, ':');
	if (colon) {
		long p = strtol(colon + 1, NULL, 10);

		if (p < 1 || p > 65535) {
			shell_error(sh, "bad port in %s", s);
			return -EINVAL;
		}
		*colon = '\0';
		proxy_port = (uint16_t)p;
	}
	if (tmp[0]) {
		strcpy(proxy_host, tmp);
	}
	proxy_addr_ok = false; /* resolve (or parse) again */
	return 0;
}

static int cmd_zweb(const struct shell *sh, size_t argc, char **argv)
{
	const char *url = NULL;

	for (size_t i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
			if (set_proxy(sh, argv[++i]) < 0) {
				return -EINVAL;
			}
		} else if (is_proxy_addr(argv[i]) && !url) {
			if (set_proxy(sh, argv[i]) < 0) {
				return -EINVAL;
			}
		} else if (!url) {
			url = argv[i];
		} else {
			shell_error(sh, "usage: zweb [-p host[:port]] [url]");
			return -EINVAL;
		}
	}
	if (sh != shell_backend_mac_get_ptr()) {
		shell_error(sh, "zweb runs on the Mac screen shell only");
		return -ENOTSUP;
	}
	shell_print(sh, "zweb via zwebproxy at %s:%u (Q, Esc or Cmd-Q returns here)", proxy_host,
		    proxy_port);
	k_msleep(100);
	shell_mac_suspend(true);
	zweb_run(url);
	shell_mac_suspend(false);
	shell_print(sh, "zweb: %u pages, last %u bytes in %u ms - 'zweb' shows the last page again",
		    (unsigned)zweb_stats.pages, (unsigned)zweb_stats.last_bytes,
		    (unsigned)zweb_stats.last_ms);
	return 0;
}

SHELL_CMD_ARG_REGISTER(zweb, NULL,
		       "Text web browser via zwebproxy: zweb [-p host[:port]] [url]\n"
		       "zweb a.b.c.d[:port] sets the proxy. Keys: Space/B page, Up/Down line,\n"
		       "12 Return follows link 12, H back, G URL, S search, / find, R reload,\n"
		       "Q/Esc/Cmd-Q quit.",
		       cmd_zweb, 1, 3);
