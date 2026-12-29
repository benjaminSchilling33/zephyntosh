/*
 * maccon runtime: main loop, macterm connection state machine, local
 * commands. Single thread: zsock_poll() on the socket with a short
 * timeout, then key events, timers and a screen flush.
 *
 *   OFFLINE -> (want) -> WAIT_NET -> (IPv4 bound) -> CONNECTING
 *     -> CONNECTED -> (EOF/error) -> BACKOFF (1,2,4..30 s) -> CONNECTING
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/version.h>
#include <maccon/maccon.h>
#include <maccon/ui.h>
#include <maccon/telnet.h>

#ifdef CONFIG_MACCON_NET
#include <zephyr/net/socket.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
#include <zephyr/sys/fdtable.h>
#ifdef CONFIG_NET_DHCPV4
#include <zephyr/net/dhcpv4.h>
#endif
#endif
#ifdef CONFIG_ARCH_POSIX
#include "posix_board_if.h"
#endif
#ifdef CONFIG_REBOOT
#include <zephyr/sys/reboot.h>
#endif

#define MACCON_VERSION "0.1"

#ifndef CONFIG_MACCON_TERM_COLS
#define CONFIG_MACCON_TERM_COLS 85
#endif
#define MAX_COLS MAX(85, CONFIG_MACCON_TERM_COLS)
#define MAX_ROWS 64

struct maccon_cfg maccon_cfg = {
	.server = CONFIG_MACCON_SERVER,
	.port = CONFIG_MACCON_PORT,
	.term = MACCON_TERM_DEFAULT,
	.autoconnect = IS_ENABLED(CONFIG_MACCON_AUTOCONNECT),
};

K_MSGQ_DEFINE(maccon_keyq, sizeof(struct mc_key), 64, 2);

void maccon_key_push(struct mc_key k)
{
	(void)k_msgq_put(&maccon_keyq, &k, K_NO_WAIT);
}

/* ------------------------------------------------------------ memory --- */

static uint8_t sb_mem[SB_MEM_SIZE(CONFIG_MACCON_SCROLLBACK_LINES, MAX_COLS)];
static char line_buf[CONFIG_MACCON_LINE_MAX + 1];
static char stash_buf[CONFIG_MACCON_LINE_MAX + 1];
static char shown_buf[CONFIG_MACCON_LINE_MAX + 1];
static char hist_pool[CONFIG_MACCON_HISTORY_POOL];
static char shadow[MAX_ROWS * MAX_COLS];

static struct ui ui;
static struct term *term;
static volatile bool active;   /* maccon owns the screen and keyboard */
static bool exit_req;          /* leave maccon_run() (shell builds) */
static bool quit_sent;         /* user sent /quit to macterm */

bool maccon_active(void)
{
	return active;
}

static void request_exit(void)
{
	if (IS_ENABLED(CONFIG_MACCON_SHELL)) {
		exit_req = true;
	}
}

/* -------------------------------------------------------- connection --- */

enum cstate { ST_OFFLINE, ST_WAIT_NET, ST_CONNECTING, ST_CONNECTED, ST_BACKOFF };

static struct {
	enum cstate state;
	bool want;            /* (re)connect automatically */
	int fd;
	int64_t deadline;     /* connect timeout / back-off end */
	int64_t since;        /* connected since */
	int64_t last_io;
	uint32_t tx_bytes, rx_bytes; /* this connection, for the status bar */
	int64_t tx_at, rx_at;        /* last send / receive */
	uint32_t backoff;     /* next back-off in seconds */
	int last_countdown;
	struct tn tn;
} cn = {.fd = -1, .backoff = 1};

static char hostport[UI_HOST_LEN];

static void set_state(enum cstate s, const char *name, const char *info)
{
	cn.state = s;
	snprintf(hostport, sizeof(hostport), "%.40s:%u", maccon_cfg.server, maccon_cfg.port);
	ui_set_status(&ui, name, hostport, info ? info : "");
}

#ifdef CONFIG_MACCON_FAKE_SERVER
/* A tiny local stand-in for macterm, used when there is no network. */
static char fake_line[128];
static size_t fake_len;

static void fake_out(const char *s)
{
	ui_server_data(&ui, s, strlen(s));
}

static void fake_connect(void)
{
	fake_out("============================================================\r\n"
		 "  opencode via macterm  -  /help for commands\r\n"
		 "  (maccon built-in fake server: no network in this build)\r\n"
		 "============================================================\r\n"
		 "\r\n> ");
}

static void fake_rx(const uint8_t *b, size_t n)
{
	char reply[200];

	for (size_t i = 0; i < n; i++) {
		if (b[i] == 3) {
			fake_out("\r\n> ");
			fake_len = 0;
		} else if (b[i] == '\r') {
			fake_line[fake_len] = 0;
			if (strncmp(fake_line, "/width ", 7) == 0 ||
			    strncmp(fake_line, "/rows ", 6) == 0) {
				snprintf(reply, sizeof(reply), "screen: (%s)\r\n\r\n> ", fake_line);
			} else if (strcmp(fake_line, "/help") == 0) {
				snprintf(reply, sizeof(reply),
					 "Type a prompt and press Return. Ctrl-C cancels a running "
					 "reply.\r\n/status  show current settings\r\n\r\n> ");
			} else if (fake_len == 0) {
				snprintf(reply, sizeof(reply), "\r\n> ");
			} else {
				snprintf(reply, sizeof(reply), "\r\nyou said: %s\r\n\r\n\r\n> ",
					 fake_line);
			}
			fake_out(reply);
			fake_len = 0;
		} else if (b[i] >= 0x20 && b[i] < 0x7f && fake_len < sizeof(fake_line) - 1) {
			fake_line[fake_len++] = (char)b[i];
		}
	}
}
#endif

static void send_bytes(const uint8_t *b, size_t n)
{
#ifdef CONFIG_MACCON_NET
	if (cn.state != ST_CONNECTED || cn.fd < 0) {
		return;
	}
	while (n > 0) {
		ssize_t w = zsock_send(cn.fd, b, n, 0);

		if (w < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				struct zsock_pollfd p = {.fd = cn.fd, .events = ZSOCK_POLLOUT};

				(void)zsock_poll(&p, 1, 1000);
				continue;
			}
			return; /* the read path will notice the error */
		}
		b += w;
		n -= (size_t)w;
		cn.tx_bytes += (uint32_t)w;
	}
	cn.last_io = cn.tx_at = k_uptime_get();
#elif defined(CONFIG_MACCON_FAKE_SERVER)
	if (cn.state == ST_CONNECTED) {
		fake_rx(b, n);
	}
#else
	ARG_UNUSED(b);
	ARG_UNUSED(n);
#endif
}

static void ui_send_cb(void *ctx, const uint8_t *b, size_t n)
{
	ARG_UNUSED(ctx);
	send_bytes(b, n);
}

static void tn_send_cb(void *ctx, const uint8_t *b, size_t n)
{
	ARG_UNUSED(ctx);
	send_bytes(b, n);
}

static void conn_close(void)
{
#ifdef CONFIG_MACCON_NET
	if (cn.fd >= 0) {
		zsock_close(cn.fd);
	}
#endif
	cn.fd = -1;
}

static void conn_fail(const char *why)
{
	char msg[96];
	bool was_connected = cn.state == ST_CONNECTED;
	int64_t now = k_uptime_get();

	conn_close();
	if (was_connected) {
		ui_connected(&ui, false);
		/* only a connection that lasted resets the back-off */
		if (now - cn.since > 10000) {
			cn.backoff = 1;
		}
	}
	if (!cn.want) {
		snprintf(msg, sizeof(msg), "disconnected: %s", why);
		ui_msg(&ui, msg);
		set_state(ST_OFFLINE, "OFFLINE", NULL);
		return;
	}
	snprintf(msg, sizeof(msg), "%s: %s - retry in %u s", was_connected ? "disconnected" : "connect failed",
		 why, cn.backoff);
	ui_msg(&ui, msg);
	cn.deadline = now + (int64_t)cn.backoff * 1000;
	cn.last_countdown = -1;
	cn.backoff = MIN(cn.backoff * 2, (uint32_t)CONFIG_MACCON_BACKOFF_MAX);
	set_state(ST_BACKOFF, "RETRY", NULL);
}

static void conn_established(void)
{
	char msg[96];

	cn.since = cn.last_io = k_uptime_get();
	cn.tx_bytes = cn.rx_bytes = 0U;
	cn.tx_at = cn.rx_at = 0;
	tn_init(&cn.tn, tn_send_cb, NULL);
	set_state(ST_CONNECTED, "CONNECTED", NULL);
	snprintf(msg, sizeof(msg), "connected to %s", hostport);
	ui_msg(&ui, msg);
	ui_connected(&ui, true);
#ifdef CONFIG_MACCON_FAKE_SERVER
	fake_connect();
#endif
}

#ifdef CONFIG_MACCON_NET
static bool resolve(struct net_sockaddr_in *sa)
{
	memset(sa, 0, sizeof(*sa));
	sa->sin_family = NET_AF_INET;
	sa->sin_port = net_htons(maccon_cfg.port);
	if (zsock_inet_pton(NET_AF_INET, maccon_cfg.server, &sa->sin_addr) == 1) {
		return true;
	}
#if defined(CONFIG_DNS_RESOLVER) || defined(CONFIG_NET_SOCKETS_OFFLOAD)
	{
		struct zsock_addrinfo hints = {.ai_family = NET_AF_INET,
					       .ai_socktype = NET_SOCK_STREAM};
		struct zsock_addrinfo *res = NULL;

		if (zsock_getaddrinfo(maccon_cfg.server, NULL, &hints, &res) == 0 && res) {
			sa->sin_addr = net_sin(res->ai_addr)->sin_addr;
			zsock_freeaddrinfo(res);
			return true;
		}
	}
#endif
	return false;
}
#endif

#ifdef CONFIG_MACCON_WAIT_IPV4
static struct net_mgmt_event_callback ip_cb;
static volatile bool ip_ready;

static void ip_handler(struct net_mgmt_event_callback *cb, uint64_t ev, struct net_if *iface)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(iface);
	if (ev == NET_EVENT_IPV4_ADDR_ADD) {
		ip_ready = true;
	}
}

static bool net_ready(void)
{
	struct net_if *iface = net_if_get_default();

	if (!ip_ready && iface && net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED)) {
		ip_ready = true;
	}
	return ip_ready;
}

static void net_wait_init(void)
{
	static bool done;

	if (done) {
		return;
	}
	done = true;
	net_mgmt_init_event_callback(&ip_cb, ip_handler, NET_EVENT_IPV4_ADDR_ADD);
	net_mgmt_add_event_callback(&ip_cb);
#if defined(CONFIG_NET_DHCPV4) && !defined(CONFIG_NET_CONFIG_SETTINGS) && \
	!defined(CONFIG_MAC_NET_STATIC_IPV4)
	if (net_if_get_default()) {
		net_dhcpv4_start(net_if_get_default());
	}
#endif
}
#else
static bool net_ready(void)
{
	return true;
}
static void net_wait_init(void)
{
}
#endif

static void conn_start(void)
{
	int64_t now = k_uptime_get();

	cn.want = true;
	if (cn.state == ST_CONNECTED || cn.state == ST_CONNECTING) {
		return;
	}
	if (!net_ready()) {
		set_state(ST_WAIT_NET, "NO IP",
			  IS_ENABLED(CONFIG_MAC_NET_STATIC_IPV4) ? "(static)" : "(DHCP)");
		return;
	}
#ifdef CONFIG_MACCON_NET
	struct net_sockaddr_in sa;
	int fd, fl, r;

	set_state(ST_CONNECTING, "CONNECTING", NULL);
	ui_flush(&ui);
	if (!resolve(&sa)) {
		conn_fail("cannot resolve host");
		return;
	}
	fd = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);
	if (fd < 0) {
		conn_fail("socket() failed");
		return;
	}
	cn.fd = fd;
	fl = zsock_fcntl(fd, ZVFS_F_GETFL, 0);
	if (fl >= 0) {
		(void)zsock_fcntl(fd, ZVFS_F_SETFL, fl | ZVFS_O_NONBLOCK);
	}
	{
		int one = 1;

		(void)zsock_setsockopt(fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_KEEPALIVE, &one,
				       sizeof(one));
	}
	r = zsock_connect(fd, (struct net_sockaddr *)&sa, sizeof(sa));
	if (r == 0) {
		conn_established();
	} else if (errno == EINPROGRESS || errno == EAGAIN) {
		cn.deadline = now + CONFIG_MACCON_CONNECT_TIMEOUT * 1000;
	} else {
		char why[32];

		snprintf(why, sizeof(why), "error %d", errno);
		conn_fail(why);
	}
#elif defined(CONFIG_MACCON_FAKE_SERVER)
	ARG_UNUSED(now);
	conn_established();
#else
	ARG_UNUSED(now);
	set_state(ST_OFFLINE, "NO NET", NULL);
#endif
}

static void conn_stop(const char *why)
{
	cn.want = false;
	if (cn.state == ST_CONNECTED || cn.state == ST_CONNECTING) {
		conn_fail(why);
	} else {
		conn_close();
		set_state(ST_OFFLINE, "OFFLINE", NULL);
	}
}

#ifdef CONFIG_MACCON_NET
static void conn_readable(void)
{
	static uint8_t rx[512];
	static uint8_t clean[512];

	for (int i = 0; i < 8; i++) {
		ssize_t n = zsock_recv(cn.fd, rx, sizeof(rx), ZSOCK_MSG_DONTWAIT);
		size_t m;

		if (n == 0) {
			conn_fail("closed by server");
			return;
		}
		if (n < 0) {
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				char why[32];

				snprintf(why, sizeof(why), "error %d", errno);
				conn_fail(why);
			}
			return;
		}
		cn.last_io = cn.rx_at = k_uptime_get();
		cn.rx_bytes += (uint32_t)n;
		m = tn_rx(&cn.tn, rx, (size_t)n, clean);
		ui_set_server_echo(&ui, cn.tn.server_echo);
		ui_server_data(&ui, (const char *)clean, m);
		if ((size_t)n < sizeof(rx)) {
			return;
		}
	}
}

static void conn_connect_done(void)
{
	int err = 0;
	net_socklen_t len = sizeof(err);

	if (zsock_getsockopt(cn.fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_ERROR, &err, &len) < 0) {
		err = errno;
	}
	if (err) {
		char why[32];

		snprintf(why, sizeof(why), "error %d", err);
		conn_fail(why);
	} else {
		conn_established();
	}
}
#endif

/* One main loop step: wait up to `ms` for socket activity. */
static void conn_poll(int ms)
{
#ifdef CONFIG_MACCON_NET
	if ((cn.state == ST_CONNECTED || cn.state == ST_CONNECTING) && cn.fd >= 0) {
		struct zsock_pollfd p = {
			.fd = cn.fd,
			.events = cn.state == ST_CONNECTED ? ZSOCK_POLLIN : ZSOCK_POLLOUT,
		};
		int r = zsock_poll(&p, 1, ms);

		if (r > 0) {
			if (cn.state == ST_CONNECTING) {
				conn_connect_done();
			} else {
				conn_readable();
			}
		} else if (r < 0 && errno != EINTR) {
			k_msleep(ms);
		}
		return;
	}
#endif
	k_msleep(ms);
}

/* How long [TX]/[RX] stay visible after a send/receive. */
#define TRAFFIC_HOLD_MS 250

static void conn_tick(int64_t now)
{
	if (cn.state == ST_CONNECTED) {
		ui_set_traffic(&ui, cn.tx_bytes, cn.rx_bytes,
			       cn.tx_at != 0 && now - cn.tx_at < TRAFFIC_HOLD_MS,
			       cn.rx_at != 0 && now - cn.rx_at < TRAFFIC_HOLD_MS);
	}
	switch (cn.state) {
	case ST_WAIT_NET:
		if (net_ready()) {
			conn_start();
		}
		break;
	case ST_BACKOFF: {
		int left = (int)((cn.deadline - now + 999) / 1000);

		if (now >= cn.deadline) {
			conn_start();
		} else if (left != cn.last_countdown) {
			char info[16];

			cn.last_countdown = left;
			snprintf(info, sizeof(info), "in %ds", left);
			ui_set_status(&ui, NULL, NULL, info);
		}
		break;
	}
	case ST_CONNECTING:
		if (now >= cn.deadline) {
			conn_fail("timeout");
		}
		break;
	case ST_CONNECTED:
#ifdef CONFIG_MACCON_NET
		if (CONFIG_MACCON_KEEPALIVE > 0 &&
		    now - cn.last_io > (int64_t)CONFIG_MACCON_KEEPALIVE * 1000) {
			static const uint8_t nop[2] = {TN_IAC, TN_NOP};

			send_bytes(nop, sizeof(nop));
			cn.last_io = now;
		}
#endif
		break;
	default:
		break;
	}
}

/* ----------------------------------------------------- local commands --- */

static void cmd_connect(const char *arg)
{
	while (*arg == ' ') {
		arg++;
	}
	if (*arg) {
		char tmp[sizeof(maccon_cfg.server)];
		char *colon;

		strncpy(tmp, arg, sizeof(tmp) - 1);
		tmp[sizeof(tmp) - 1] = 0;
		colon = strrchr(tmp, ':');
		if (colon) {
			*colon = 0;
			maccon_cfg.port = (uint16_t)atoi(colon + 1);
		}
		strcpy(maccon_cfg.server, tmp);
	}
	if (cn.state == ST_CONNECTED || cn.state == ST_CONNECTING) {
		bool w = cn.want;

		cn.want = false;
		conn_fail("reconnect");
		cn.want = w;
	}
	cn.backoff = 1;
	conn_start();
}

static void cmd_about(void)
{
	char m[100];

	snprintf(m, sizeof(m), "maccon %s on Zephyr %s, board %s", MACCON_VERSION,
		 KERNEL_VERSION_STRING, CONFIG_BOARD);
	ui_msg(&ui, m);
	snprintf(m, sizeof(m), "screen %ux%u (%s), server sees %dx%d, scrollback %lu lines",
		 term->cols, term->rows, ui.grid ? "grid" : "stream", ui_server_width(&ui),
		 ui_server_rows(&ui), (unsigned long)ui.sb.cap);
	ui_msg(&ui, m);
}

static void cmd_ip(void)
{
#if defined(CONFIG_MACCON_NET) && defined(CONFIG_NET_IPV4)
	struct net_if *iface = net_if_get_default();
	struct net_in_addr *a = iface ? net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED)
				      : NULL;
	char s[NET_INET_ADDRSTRLEN], m[64];

	if (a) {
		net_addr_ntop(NET_AF_INET, a, s, sizeof(s));
		snprintf(m, sizeof(m), "ipv4 %s", s);
	} else {
		snprintf(m, sizeof(m), "no IPv4 address on the default interface");
	}
	ui_msg(&ui, m);
#else
	ui_msg(&ui, "no IPv4 networking in this build");
#endif
}

static void local_cmd_cb(void *ctx, const char *cmd)
{
	ARG_UNUSED(ctx);
	if (strncmp(cmd, "connect", 7) == 0 && (cmd[7] == 0 || cmd[7] == ' ')) {
		cmd_connect(cmd + 7);
	} else if (strcmp(cmd, "disconnect") == 0) {
		conn_stop("by user");
	} else if (strcmp(cmd, "about") == 0) {
		cmd_about();
	} else if (strcmp(cmd, "ip") == 0) {
		cmd_ip();
	} else if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
		/* ui printed the generic help already */
	} else if (IS_ENABLED(CONFIG_MACCON_SHELL) &&
		   (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0)) {
		request_exit();
	} else if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "reboot") == 0) {
		ui_msg(&ui, "bye");
		ui_flush(&ui);
		conn_close();
#ifdef CONFIG_ARCH_POSIX
		posix_exit(0);
#elif defined(CONFIG_REBOOT)
		sys_reboot(SYS_REBOOT_COLD);
#endif
	} else {
		char m[80];

		snprintf(m, sizeof(m), "unknown local command :%.40s (try :help)", cmd);
		ui_msg(&ui, m);
	}
}

static void action_cb(void *ctx, enum ui_action a)
{
	ARG_UNUSED(ctx);
	switch (a) {
	case UI_ACT_RECONNECT:
		cmd_connect("");
		break;
	case UI_ACT_DISCONNECT:
		conn_stop("by user");
		break;
	case UI_ACT_QUIT_SENT:
		cn.want = false; /* the server will close; stay offline */
		quit_sent = true;
		break;
	case UI_ACT_EXIT:
		request_exit();
		break;
	}
}

/* --------------------------------------------------------------- main --- */

static struct term *pick_term(void)
{
	struct term *t = NULL;
	int8_t want = maccon_cfg.term;

#ifdef CONFIG_MACCON_TERM_MACTEXT
	if (want == MACCON_TERM_DEFAULT || want == MACCON_TERM_SCREEN) {
		t = maccon_term_mactext();
	}
#endif
#ifdef CONFIG_MACCON_TERM_UART
	if (!t) {
		bool ansi = want == MACCON_TERM_ANSI ||
			    (want == MACCON_TERM_DEFAULT &&
			     IS_ENABLED(CONFIG_MACCON_TERM_UART_ANSI_DEFAULT));
		t = maccon_term_uart(ansi);
	}
#endif
	ARG_UNUSED(want);
	return t;
}

int maccon_run(void)
{
	struct ui_cb cb = {
		.send = ui_send_cb,
		.local_cmd = local_cmd_cb,
		.action = action_cb,
	};
	struct ui_mem m;
	struct mc_key k;

	exit_req = false;
	quit_sent = false;
	cn.state = ST_OFFLINE;
	cn.want = false;
	cn.fd = -1;
	cn.backoff = 1;
	k_msgq_purge(&maccon_keyq);
	term = pick_term();
	if (!term) {
		printk("maccon: no terminal backend\n");
		return -ENODEV;
	}
	if (term->cols > MAX_COLS) {
		term->cols = MAX_COLS;
	}
	if (term->rows > MAX_ROWS) {
		term->rows = MAX_ROWS;
	}
	m = (struct ui_mem){
		.sb = sb_mem,
		.sb_lines = sizeof(sb_mem) / (term->cols + 1u),
		.line = line_buf,
		.stash = stash_buf,
		.shown = shown_buf,
		.line_max = CONFIG_MACCON_LINE_MAX,
		.hist = hist_pool,
		.hist_size = sizeof(hist_pool),
		.hist_max = CONFIG_MACCON_HISTORY_ENTRIES,
		.shadow = shadow,
	};
	ui_init(&ui, term, &cb, &m);
	ui_set_autosize(&ui, IS_ENABLED(CONFIG_MACCON_AUTOSIZE), CONFIG_MACCON_WIDTH_MARGIN);
#ifdef CONFIG_MACCON_INPUT_KBD
	maccon_input_kbd_init();
#endif
	net_wait_init();
	set_state(ST_OFFLINE, "OFFLINE", NULL);
	active = true;
	ui_msg(&ui, IS_ENABLED(CONFIG_MACCON_SHELL)
		    ? "maccon " MACCON_VERSION " - :help for keys, Cmd-Q or :quit back to the shell"
		    : "maccon " MACCON_VERSION " - :help for keys and local commands");
	if (maccon_cfg.autoconnect) {
		conn_start();
	}
	ui_flush(&ui);

	int64_t last_flush = 0;

	for (;;) {
		int64_t now;
		uint32_t rx0 = cn.rx_bytes;
		bool keys = false;

		conn_poll(CONFIG_MACCON_POLL_MS);
		now = k_uptime_get();
#ifdef CONFIG_MACCON_INPUT_UART
		maccon_input_uart_poll(now);
#endif
		while (k_msgq_get(&maccon_keyq, &k, K_NO_WAIT) == 0) {
			if (IS_ENABLED(CONFIG_MACCON_SHELL) && quit_sent &&
			    cn.state == ST_OFFLINE) {
				/* macterm closed after /quit: any key -> shell */
				exit_req = true;
				break;
			}
			ui_key(&ui, k);
			keys = true;
		}
		conn_tick(now);
		if (IS_ENABLED(CONFIG_MACCON_SHELL) && quit_sent && cn.state == ST_OFFLINE &&
		    !exit_req) {
			static int64_t hinted;

			if (hinted != cn.since) {
				hinted = cn.since;
				ui_msg(&ui, "connection closed - press any key for the shell");
			}
		}
		/*
		 * While the server keeps sending, draw at most every
		 * CONFIG_MACCON_RX_FLUSH_MS: one scroll by several lines costs
		 * about as much as one by a single line on the compact Macs.
		 * Keys and the end of a burst are drawn at once.
		 */
		if (cn.rx_bytes == rx0 || keys || exit_req ||
		    now - last_flush >= CONFIG_MACCON_RX_FLUSH_MS) {
			ui_flush(&ui);
			last_flush = now;
		}
		if (exit_req) {
			break;
		}
	}
	conn_close();
	if (cn.state == ST_CONNECTED) {
		ui_connected(&ui, false);
	}
	cn.state = ST_OFFLINE;
	active = false;
	return 0;
}
