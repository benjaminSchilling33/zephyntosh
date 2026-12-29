/* Telnet-lite receive filter, see maccon/telnet.h */
#include <string.h>
#include <maccon/telnet.h>

enum { S_DATA, S_IAC, S_OPT };

void tn_init(struct tn *t, tn_send_fn send, void *ctx)
{
	memset(t, 0, sizeof(*t));
	t->send = send;
	t->send_ctx = ctx;
}

static void reply(struct tn *t, uint8_t cmd, uint8_t opt)
{
	uint8_t *bm = t->sent[cmd - TN_WILL]; /* WILL=251 .. DONT=254 */
	uint8_t bit = (uint8_t)(1u << (opt & 7));

	if (bm[opt >> 3] & bit) {
		return;
	}
	bm[opt >> 3] |= bit;
	if (t->send) {
		uint8_t b[3] = {TN_IAC, cmd, opt};

		t->send(t->send_ctx, b, sizeof(b));
	}
}

static void negotiate(struct tn *t, uint8_t cmd, uint8_t opt)
{
	switch (cmd) {
	case TN_WILL:
		if (opt == TN_OPT_SGA) {
			reply(t, TN_DO, opt);
		} else if (opt == TN_OPT_ECHO) {
			reply(t, TN_DO, opt);
			t->server_echo = true;
		} else {
			reply(t, TN_DONT, opt);
		}
		break;
	case TN_DO:
		if (opt == TN_OPT_SGA) {
			reply(t, TN_WILL, opt);
		} else {
			reply(t, TN_WONT, opt);
		}
		break;
	case TN_WONT:
		if (opt == TN_OPT_ECHO) {
			t->server_echo = false;
		}
		break;
	default: /* DONT: nothing to do, we never enable anything but SGA */
		break;
	}
}

static inline bool keep(uint8_t b)
{
	return (b >= 0x20 && b < 0x7f) || b == '\r' || b == '\n' || b == '\b' ||
	       b == '\t' || b == '\a';
}

size_t tn_rx(struct tn *t, const uint8_t *in, size_t n, uint8_t *out)
{
	size_t o = 0;

	for (size_t i = 0; i < n; i++) {
		uint8_t b = in[i];

		switch (t->state) {
		case S_IAC:
			t->state = S_DATA;
			if (b >= TN_WILL && b <= TN_DONT) {
				t->cmd = b;
				t->state = S_OPT;
			} else if (b == TN_SB) {
				t->in_sb = true;
			} else if (b == TN_SE) {
				t->in_sb = false;
			}
			/* IAC IAC = 0xFF data: non-ASCII, dropped. Others ignored. */
			break;
		case S_OPT:
			t->state = S_DATA;
			if (!t->in_sb) {
				negotiate(t, t->cmd, b);
			}
			break;
		default:
			if (b == TN_IAC) {
				t->state = S_IAC;
			} else if (!t->in_sb && keep(b)) {
				out[o++] = b;
			}
			break;
		}
	}
	return o;
}
