/*
 * zweb core: zwebproxy protocol parser and page store.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/ztest.h>
#include <mac/web.h>

static char buf[4096];
static uint32_t off[64];
static struct web_page pg;
static struct web_rx rx;
static int ev_count[WEB_EV_ERROR + 1];
static enum web_ev last_ev;

static void cb(void *ctx, enum web_ev ev)
{
	ARG_UNUSED(ctx);
	ev_count[ev]++;
	last_ev = ev;
}

static void feed_chunks(const char *s, size_t chunk)
{
	size_t n = strlen(s);

	for (size_t i = 0; i < n; i += chunk) {
		web_rx_feed(&rx, &pg, s + i, MIN(chunk, n - i), cb, NULL);
	}
}

static void *setup(void)
{
	return NULL;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	web_page_init(&pg, buf, sizeof(buf), off, ARRAY_SIZE(off));
	web_rx_init(&rx);
	memset(ev_count, 0, sizeof(ev_count));
	last_ev = WEB_EV_NONE;
}

static const char page[] = "OK 1a2b3c4d zwebproxy/0.1\n"
			   "P 42 4 2 29 200\n"
			   "U https://example.org/\n"
			   "T Example\n"
			   "\x01Heading\n"
			   "\n"
			   "[1]link one\n"
			   "[2]two\n";

ZTEST(web_core, test_page_any_chunking)
{
	static const size_t chunks[] = {1, 2, 3, 7, 16, 1000};

	for (size_t c = 0; c < ARRAY_SIZE(chunks); c++) {
		before(NULL);
		feed_chunks(page, chunks[c]);
		zassert_equal(ev_count[WEB_EV_HELLO], 1);
		zassert_str_equal(rx.sid, "1a2b3c4d");
		zassert_equal(ev_count[WEB_EV_PAGE_START], 1);
		zassert_equal(ev_count[WEB_EV_PAGE_DONE], 1);
		zassert_equal(last_ev, WEB_EV_PAGE_DONE);
		zassert_equal(pg.pid, 42);
		zassert_equal(pg.total_lines, 4);
		zassert_equal(pg.nlinks, 2);
		zassert_equal(pg.total_bytes, 29);
		zassert_equal(pg.rx_bytes, 29);
		zassert_equal(pg.status, 200);
		zassert_true(pg.complete);
		zassert_false(pg.overflow);
		zassert_str_equal(pg.url, "https://example.org/");
		zassert_str_equal(pg.title, "Example");
		zassert_equal(pg.nlines, 4);
		zassert_str_equal(web_page_line(&pg, 0), "\x01Heading");
		zassert_str_equal(web_page_line(&pg, 1), "");
		zassert_str_equal(web_page_line(&pg, 3), "[2]two");
		zassert_str_equal(web_page_line(&pg, 4), "");
		zassert_false(web_rx_in_page(&rx));
	}
}

ZTEST(web_core, test_body_lines_look_like_commands)
{
	/* body lines are counted, never parsed: "M x" and "P 1" are text */
	feed_chunks("P 1 3 0 12 200\nU u\nT t\nM x\nP 1\nX\nM after\n", 5);
	zassert_equal(pg.nlines, 3);
	zassert_str_equal(web_page_line(&pg, 0), "M x");
	zassert_str_equal(web_page_line(&pg, 2), "X");
	zassert_equal(ev_count[WEB_EV_MSG], 1); /* "M after" */
	zassert_str_equal(rx.msg, "after");
}

ZTEST(web_core, test_progress_events)
{
	feed_chunks("P 7 2 0 8 200\nU u\nT t\nabc\n", 100);
	zassert_equal(ev_count[WEB_EV_LINES], 1);
	zassert_true(web_rx_in_page(&rx));
	zassert_false(pg.complete);
	zassert_equal(pg.nlines, 1);
	feed_chunks("def\n", 100);
	zassert_equal(ev_count[WEB_EV_PAGE_DONE], 1);
	zassert_true(pg.complete);
}

ZTEST(web_core, test_empty_page)
{
	feed_chunks("P 3 0 0 0 404\nU u\nT Not found\n", 4);
	zassert_equal(ev_count[WEB_EV_PAGE_DONE], 1);
	zassert_equal(pg.status, 404);
	zassert_equal(pg.nlines, 0);
}

ZTEST(web_core, test_ask_msg_error)
{
	feed_chunks("A 42 5\nSearch q\ncurrent value\nM [3] checked\nX page expired\n", 3);
	zassert_equal(ev_count[WEB_EV_ASK], 1);
	zassert_equal(rx.ask_pid, 42);
	zassert_equal(rx.ask_n, 5);
	zassert_str_equal(rx.value, "current value");
	zassert_equal(ev_count[WEB_EV_MSG], 1);
	zassert_equal(ev_count[WEB_EV_ERROR], 1);
	zassert_str_equal(rx.msg, "page expired");
}

ZTEST(web_core, test_sanitize_and_crlf)
{
	char out[8];

	feed_chunks("P 1 1 0 6 200\r\nU u\r\nT t\r\na\tb\xffz\r\n", 2);
	zassert_str_equal(web_page_line(&pg, 0), "a b?z");
	zassert_equal(web_sanitize(out, sizeof(out), "ab\ncdefghij"), 7);
	zassert_str_equal(out, "ab cdef");
}

ZTEST(web_core, test_overflow_lines_and_bytes)
{
	static char small[16];
	static uint32_t soff[3];
	char hdr[64];

	web_page_init(&pg, small, sizeof(small), soff, ARRAY_SIZE(soff));
	/* table full: 5 lines announced, 3 fit */
	feed_chunks("P 1 5 0 10 200\nU u\nT t\na\nb\nc\nd\ne\nM next\n", 3);
	zassert_equal(pg.nlines, 3);
	zassert_true(pg.overflow);
	zassert_true(pg.complete);
	zassert_equal(ev_count[WEB_EV_MSG], 1); /* stream stays in sync */

	/* buffer full in the middle of a line */
	before(NULL);
	web_page_init(&pg, small, sizeof(small), soff, ARRAY_SIZE(soff));
	snprintf(hdr, sizeof(hdr), "P 2 2 0 30 200\nU u\nT t\n");
	feed_chunks(hdr, 4);
	feed_chunks("0123456789abcdefghij\nxyz\nM ok\n", 4);
	zassert_true(pg.overflow);
	zassert_equal(pg.nlines, 1);
	zassert_true(strlen(web_page_line(&pg, 0)) < sizeof(small));
	zassert_equal(ev_count[WEB_EV_PAGE_DONE], 1);
	zassert_equal(ev_count[WEB_EV_MSG], 1);
}

ZTEST(web_core, test_new_page_resets)
{
	feed_chunks(page, 9);
	feed_chunks("P 43 1 0 4 200\nU v\nT Second\none\n", 9);
	zassert_equal(pg.pid, 43);
	zassert_equal(pg.nlines, 1);
	zassert_str_equal(pg.title, "Second");
	zassert_str_equal(web_page_line(&pg, 0), "one");
}

ZTEST(web_core, test_find)
{
	int col;

	feed_chunks(page, 50);
	zassert_equal(web_page_find(&pg, "LINK", 0, 0, &col), 2);
	zassert_equal(col, 3);
	zassert_equal(web_page_find(&pg, "link", 2, 4, &col), -1);
	zassert_equal(web_page_find(&pg, "two", 0, 0, &col), 3);
	zassert_equal(web_page_find(&pg, "", 0, 0, &col), -1);
	zassert_equal(web_page_find(&pg, "nothing", 0, 0, &col), -1);
}

ZTEST_SUITE(web_core, NULL, setup, before, NULL, NULL);
