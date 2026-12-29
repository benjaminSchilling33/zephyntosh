#include <string.h>
#include <zephyr/ztest.h>
#include <maccon/lineedit.h>

#define LE_TEST_MAX 20

static char buf[LE_TEST_MAX + 1], stash[LE_TEST_MAX + 1], pool[24];
static struct le e;

static void before(void *f)
{
	ARG_UNUSED(f);
	le_init(&e, buf, stash, LE_TEST_MAX, pool, sizeof(pool), 3);
}

static enum le_result key(uint16_t c)
{
	return le_key(&e, (struct mc_key){.code = c});
}

static void type(const char *s)
{
	while (*s) {
		key((uint8_t)*s++);
	}
}

ZTEST(lineedit, test_insert_move_delete)
{
	type("helo");
	key(MC_KEY_LEFT);
	type("l");
	zassert_str_equal(e.buf, "hello");
	zassert_equal(e.cur, 4);
	key(MC_KEY_HOME);
	key(MC_KEY_DEL);
	zassert_str_equal(e.buf, "ello");
	key(MC_KEY_END);
	key(0x7f);
	key(0x08);
	zassert_str_equal(e.buf, "el");
	zassert_equal(key(MC_CTRL('A')), LE_CHANGED);
	zassert_equal(e.cur, 0);
	zassert_equal(key(0x08), LE_NONE, "backspace at start");
	key(MC_CTRL('E'));
	zassert_equal(e.cur, 2);
}

ZTEST(lineedit, test_kill_word_line)
{
	type("foo bar  baz");
	key(MC_CTRL('W'));
	zassert_str_equal(e.buf, "foo bar  ");
	key(MC_CTRL('W'));
	zassert_str_equal(e.buf, "foo ");
	key(MC_KEY_HOME);
	key(MC_KEY_RIGHT);
	key(MC_CTRL('K'));
	zassert_str_equal(e.buf, "f");
	key(MC_CTRL('U'));
	zassert_str_equal(e.buf, "");
	type("abc");
	key(0x1b);
	zassert_str_equal(e.buf, "", "Esc clears");
}

ZTEST(lineedit, test_max_length)
{
	for (int i = 0; i < LE_TEST_MAX + 5; i++) {
		key('x');
	}
	zassert_equal(e.len, LE_TEST_MAX);
	zassert_equal(key('y'), LE_NONE);
}

ZTEST(lineedit, test_submit_and_history)
{
	type("one");
	zassert_equal(key('\r'), LE_SUBMIT);
	le_commit(&e);
	zassert_str_equal(e.buf, "");
	type("two");
	le_commit(&e);
	type("two");
	le_commit(&e); /* duplicate of newest: not stored */
	zassert_equal(e.hcount, 2);
	type("draft");
	key(MC_KEY_UP);
	zassert_str_equal(e.buf, "two");
	key(MC_KEY_UP);
	zassert_str_equal(e.buf, "one");
	key(MC_KEY_UP);
	zassert_str_equal(e.buf, "one", "stays at oldest");
	key(MC_KEY_DOWN);
	zassert_str_equal(e.buf, "two");
	key(MC_KEY_DOWN);
	zassert_str_equal(e.buf, "draft", "draft restored");
	zassert_equal(e.hpos, -1);
}

ZTEST(lineedit, test_history_eviction)
{
	/* hmax 3 entries */
	const char *w[] = {"aa", "bb", "cc", "dd"};

	for (int i = 0; i < 4; i++) {
		le_set(&e, w[i]);
		le_commit(&e);
	}
	zassert_equal(e.hcount, 3);
	zassert_str_equal(le_hist(&e, 0), "bb");
	/* pool 24 bytes: a long entry evicts by size */
	le_set(&e, "0123456789abcdefghi"); /* 19 + 1 */
	le_commit(&e);
	zassert_equal(e.hcount, 2, "got %u", e.hcount);
	zassert_str_equal(le_hist(&e, 0), "dd");
	zassert_str_equal(le_hist(&e, 1), "0123456789abcdefghi");
}

ZTEST(lineedit, test_modified_arrows_unhandled)
{
	zassert_equal(le_key(&e, (struct mc_key){MC_KEY_UP, MC_MOD_SHIFT}), LE_UNHANDLED);
	zassert_equal(le_key(&e, (struct mc_key){'.', MC_MOD_CMD}), LE_UNHANDLED);
	zassert_equal(le_key(&e, (struct mc_key){MC_KEY_PGUP, 0}), LE_UNHANDLED);
}

ZTEST_SUITE(lineedit, NULL, NULL, before, NULL, NULL);
