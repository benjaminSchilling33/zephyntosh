#include <string.h>
#include <zephyr/ztest.h>
#include <maccon/vtkeys.h>

static struct vtk v;
static struct mc_key keys[16];
static int nk;

static void feed(const char *s)
{
	nk = 0;
	while (*s) {
		if (vtk_feed(&v, (uint8_t)*s++, &keys[nk])) {
			nk++;
		}
	}
}

static void before(void *f)
{
	ARG_UNUSED(f);
	vtk_init(&v);
}

ZTEST(vtkeys, test_plain_and_return)
{
	feed("ab\r\nc\n\x03");
	zassert_equal(nk, 6);
	zassert_equal(keys[0].code, 'a');
	zassert_equal(keys[2].code, '\r');
	zassert_equal(keys[3].code, 'c', "CR LF is one Return");
	zassert_equal(keys[4].code, '\r', "lone LF is Return");
	zassert_equal(keys[5].code, 3);
}

ZTEST(vtkeys, test_arrows_and_tilde)
{
	feed("\033[A\033OB\033[5~\033[6~\033[3~\033[H\033[4~");
	zassert_equal(nk, 7);
	zassert_equal(keys[0].code, MC_KEY_UP);
	zassert_equal(keys[1].code, MC_KEY_DOWN);
	zassert_equal(keys[2].code, MC_KEY_PGUP);
	zassert_equal(keys[3].code, MC_KEY_PGDN);
	zassert_equal(keys[4].code, MC_KEY_DEL);
	zassert_equal(keys[5].code, MC_KEY_HOME);
	zassert_equal(keys[6].code, MC_KEY_END);
	zassert_equal(keys[0].mods, 0);
}

ZTEST(vtkeys, test_modifiers)
{
	feed("\033[1;2A\033[1;3B\033[1;5C\033[5;3~");
	zassert_equal(nk, 4);
	zassert_equal(keys[0].mods, MC_MOD_SHIFT);
	zassert_equal(keys[1].mods, MC_MOD_CMD);
	zassert_equal(keys[2].code, MC_KEY_RIGHT);
	zassert_equal(keys[2].mods, MC_MOD_CTRL);
	zassert_equal(keys[3].code, MC_KEY_PGUP);
	zassert_equal(keys[3].mods, MC_MOD_CMD);
}

ZTEST(vtkeys, test_alt_and_lone_esc)
{
	struct mc_key k;

	feed("\033.\033R");
	zassert_equal(nk, 2);
	zassert_equal(keys[0].code, '.');
	zassert_equal(keys[0].mods, MC_MOD_CMD);
	zassert_equal(keys[1].code, 'r');
	zassert_equal(keys[1].mods, MC_MOD_CMD | MC_MOD_SHIFT);
	feed("\033");
	zassert_equal(nk, 0);
	zassert_true(vtk_idle(&v, &k));
	zassert_equal(k.code, 0x1b);
	zassert_false(vtk_idle(&v, &k));
	feed("x");
	zassert_equal(keys[0].code, 'x');
}

ZTEST(vtkeys, test_fkeys)
{
	feed("\033OP\033[15~\033[24~");
	zassert_equal(nk, 3);
	zassert_equal(keys[0].code, MC_KEY_F1);
	zassert_equal(keys[1].code, MC_KEY_F1 + 4);
	zassert_equal(keys[2].code, MC_KEY_F1 + 11);
}

ZTEST_SUITE(vtkeys, NULL, NULL, before, NULL, NULL);
