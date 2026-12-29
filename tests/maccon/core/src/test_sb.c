#include <string.h>
#include <zephyr/ztest.h>
#include <maccon/sb.h>

#define COLS 10
#define CAP  5

static uint8_t mem[SB_MEM_SIZE(CAP, COLS)];
static struct sb s;

static void before(void *f)
{
	ARG_UNUSED(f);
	sb_init(&s, mem, CAP, COLS);
}

static void check_line(uint32_t abs, const char *want)
{
	int len;
	const char *l = sb_line(&s, abs, &len);

	zassert_not_null(l, "line %u missing", abs);
	zassert_equal(len, (int)strlen(want), "line %u len %d want '%s'", abs, len, want);
	zassert_mem_equal(l, want, (size_t)len);
}

static void w(const char *str)
{
	sb_write(&s, str, strlen(str));
}

ZTEST(sb, test_crlf_lines)
{
	w("one\r\ntwo\r\nthr");
	zassert_equal(s.first, 0);
	zassert_equal(s.last, 2);
	check_line(0, "one");
	check_line(1, "two");
	check_line(2, "thr");
	zassert_equal(s.col, 3);
}

ZTEST(sb, test_deferred_wrap)
{
	w("0123456789"); /* exactly COLS */
	zassert_equal(s.last, 0, "no wrap yet");
	zassert_equal(s.col, COLS);
	w("\r\nx");
	zassert_equal(s.last, 1, "CR LF after a full line: no blank line");
	check_line(0, "0123456789");
	check_line(1, "x");
}

ZTEST(sb, test_soft_wrap)
{
	w("0123456789abc");
	zassert_equal(s.last, 1);
	check_line(0, "0123456789");
	check_line(1, "abc");
}

ZTEST(sb, test_tab_bs_cr_overwrite)
{
	w("a\tb");
	check_line(0, "a       b");
	w("\rXY\bZ");
	check_line(0, "XZ      b");
	w("\a");
	zassert_true(s.bell);
}

ZTEST(sb, test_ring_eviction)
{
	for (int i = 0; i < 8; i++) {
		char b[8];

		b[0] = (char)('0' + i);
		b[1] = '\n';
		sb_write(&s, b, 2);
	}
	/* lines 0..8 written (8 is empty current line), CAP 5 kept */
	zassert_equal(s.last, 8);
	zassert_equal(s.first, 4);
	zassert_equal(sb_count(&s), CAP);
	check_line(4, "4");
	check_line(7, "7");
	check_line(8, "");
	{
		int len;

		zassert_is_null(sb_line(&s, 3, &len));
	}
}

ZTEST(sb, test_dirty_tracking)
{
	w("abc\r\n");
	sb_clean(&s);
	zassert_equal(s.dirty_line, SB_CLEAN);
	w("de");
	zassert_equal(s.dirty_line, 1);
	zassert_equal(s.dirty_col, 0);
	sb_clean(&s);
	w("f");
	zassert_equal(s.dirty_line, 1);
	zassert_equal(s.dirty_col, 2);
	sb_clean(&s);
	w("\rdef"); /* identical overwrite is not a change */
	zassert_equal(s.dirty_line, SB_CLEAN);
}

ZTEST(sb, test_clear_keeps_numbering)
{
	w("a\nb\nc");
	sb_clear(&s);
	zassert_equal(s.first, 3);
	zassert_equal(s.last, 3);
	check_line(3, "");
}

ZTEST_SUITE(sb, NULL, NULL, before, NULL, NULL);
