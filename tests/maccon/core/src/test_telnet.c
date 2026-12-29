#include <string.h>
#include <zephyr/ztest.h>
#include <maccon/telnet.h>

static uint8_t sent[64];
static size_t nsent;

static void cap_send(void *ctx, const uint8_t *b, size_t n)
{
	ARG_UNUSED(ctx);
	memcpy(sent + nsent, b, n);
	nsent += n;
}

static struct tn t;
static uint8_t out[256];

static void before(void *f)
{
	ARG_UNUSED(f);
	nsent = 0;
	tn_init(&t, cap_send, NULL);
}

ZTEST(telnet, test_will_sga_reply_once)
{
	const uint8_t in[] = {TN_IAC, TN_WILL, TN_OPT_SGA, 'h', 'i', TN_IAC, TN_WILL, TN_OPT_SGA};
	size_t n = tn_rx(&t, in, sizeof(in), out);

	zassert_equal(n, 2);
	zassert_mem_equal(out, "hi", 2);
	zassert_equal(nsent, 3, "reply sent once");
	zassert_equal(sent[0], TN_IAC);
	zassert_equal(sent[1], TN_DO);
	zassert_equal(sent[2], TN_OPT_SGA);
}

ZTEST(telnet, test_refuse_options)
{
	const uint8_t in[] = {TN_IAC, TN_DO, 31 /* NAWS */, TN_IAC, TN_DO, 24 /* TTYPE */,
			      TN_IAC, TN_WILL, 5, TN_IAC, TN_DO, TN_OPT_SGA,
			      TN_IAC, TN_DONT, 1, TN_IAC, TN_WONT, 7};
	const uint8_t want[] = {TN_IAC, TN_WONT, 31, TN_IAC, TN_WONT, 24, TN_IAC, TN_DONT, 5,
				TN_IAC, TN_WILL, TN_OPT_SGA};

	zassert_equal(tn_rx(&t, in, sizeof(in), out), 0);
	zassert_equal(nsent, sizeof(want));
	zassert_mem_equal(sent, want, sizeof(want));
	zassert_false(t.server_echo);
}

ZTEST(telnet, test_server_echo)
{
	const uint8_t on[] = {TN_IAC, TN_WILL, TN_OPT_ECHO};
	const uint8_t off[] = {TN_IAC, TN_WONT, TN_OPT_ECHO};

	tn_rx(&t, on, sizeof(on), out);
	zassert_true(t.server_echo);
	zassert_equal(sent[1], TN_DO);
	tn_rx(&t, off, sizeof(off), out);
	zassert_false(t.server_echo);
}

ZTEST(telnet, test_split_across_reads)
{
	const uint8_t a[] = {'a', TN_IAC};
	const uint8_t b[] = {TN_WILL};
	const uint8_t c[] = {TN_OPT_SGA, 'b'};
	size_t n = 0;

	n += tn_rx(&t, a, sizeof(a), out + n);
	n += tn_rx(&t, b, sizeof(b), out + n);
	n += tn_rx(&t, c, sizeof(c), out + n);
	zassert_equal(n, 2);
	zassert_mem_equal(out, "ab", 2);
	zassert_equal(nsent, 3);
}

ZTEST(telnet, test_subneg_and_iac_iac_and_sanitize)
{
	const uint8_t in[] = {'x', TN_IAC, TN_SB, 24, 0, 'J', 'U', 'N', 'K', TN_IAC, TN_SE,
			      'y', TN_IAC, TN_IAC, 0x1b, '[', '1', 'm', 0x80, 0xe9, 0x7f, 0x00,
			      '\r', '\n', '\t', '\b', '\a', TN_IAC, TN_NOP, TN_IAC, TN_IP, 'z'};
	size_t n = tn_rx(&t, in, sizeof(in), out);
	const char want[] = "xy[1m\r\n\t\b\az";

	zassert_equal(n, strlen(want), "got %u", (unsigned int)n);
	zassert_mem_equal(out, want, n);
	zassert_equal(nsent, 0);
}

ZTEST_SUITE(telnet, NULL, NULL, before, NULL, NULL);
