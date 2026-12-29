/* Line editor with history, see maccon/lineedit.h */
#include <string.h>
#include <maccon/lineedit.h>

void le_init(struct le *e, char *buf, char *stash, uint16_t max, char *hpool, size_t hsize,
	     uint16_t hmax)
{
	memset(e, 0, sizeof(*e));
	e->buf = buf;
	e->stash = stash;
	e->max = max;
	e->hpool = hpool;
	e->hsize = hsize;
	e->hmax = hmax;
	e->hpos = -1;
	e->buf[0] = 0;
	e->stash[0] = 0;
}

void le_clear(struct le *e)
{
	e->len = e->cur = 0;
	e->buf[0] = 0;
}

void le_set(struct le *e, const char *s)
{
	size_t n = strlen(s);

	if (n > e->max) {
		n = e->max;
	}
	memcpy(e->buf, s, n);
	e->buf[n] = 0;
	e->len = e->cur = (uint16_t)n;
}

const char *le_hist(const struct le *e, int i)
{
	const char *p = e->hpool;

	if (i < 0 || i >= e->hcount) {
		return NULL;
	}
	while (i--) {
		p += strlen(p) + 1;
	}
	return p;
}

static void hist_drop_oldest(struct le *e)
{
	size_t l = strlen(e->hpool) + 1;

	memmove(e->hpool, e->hpool + l, e->hused - l);
	e->hused -= l;
	e->hcount--;
}

void le_commit(struct le *e)
{
	size_t n = e->len;
	const char *newest = le_hist(e, e->hcount - 1);

	if (n > 0 && e->hsize > 0 && e->hmax > 0 && n + 1 <= e->hsize &&
	    !(newest && strcmp(newest, e->buf) == 0)) {
		while (e->hcount >= e->hmax || e->hused + n + 1 > e->hsize) {
			hist_drop_oldest(e);
		}
		memcpy(e->hpool + e->hused, e->buf, n + 1);
		e->hused += n + 1;
		e->hcount++;
	}
	e->hpos = -1;
	e->stash[0] = 0;
	le_clear(e);
}

static void hist_move(struct le *e, int dir)
{
	int np = e->hpos;

	if (e->hcount == 0) {
		return;
	}
	if (dir < 0) { /* older */
		np = (np < 0) ? e->hcount - 1 : (np > 0 ? np - 1 : 0);
	} else {
		if (np < 0) {
			return;
		}
		np = (np + 1 < e->hcount) ? np + 1 : -1;
	}
	if (e->hpos < 0 && np >= 0) {
		memcpy(e->stash, e->buf, e->len + 1u);
	}
	e->hpos = np;
	le_set(e, np < 0 ? e->stash : le_hist(e, np));
}

static void del_range(struct le *e, uint16_t from, uint16_t to)
{
	memmove(e->buf + from, e->buf + to, e->len - to + 1u);
	e->len -= to - from;
	e->cur = from;
}

enum le_result le_key(struct le *e, struct mc_key k)
{
	uint16_t c = k.code;

	if (k.mods & MC_MOD_CMD) {
		return LE_UNHANDLED;
	}
	if (c >= 0x20 && c < 0x7f) {
		if (e->len >= e->max) {
			return LE_NONE;
		}
		memmove(e->buf + e->cur + 1, e->buf + e->cur, e->len - e->cur + 1u);
		e->buf[e->cur++] = (char)c;
		e->len++;
		return LE_CHANGED;
	}
	switch (c) {
	case '\r':
	case '\n':
		return LE_SUBMIT;
	case 0x08:
	case 0x7f:
		if (e->cur == 0) {
			return LE_NONE;
		}
		del_range(e, e->cur - 1, e->cur);
		return LE_CHANGED;
	case MC_KEY_DEL:
	case MC_CTRL('D'):
		if (e->cur >= e->len) {
			return LE_NONE;
		}
		del_range(e, e->cur, e->cur + 1);
		return LE_CHANGED;
	case MC_KEY_LEFT:
	case MC_CTRL('B'):
		if (k.mods & (MC_MOD_SHIFT | MC_MOD_CTRL) && c == MC_KEY_LEFT) {
			return LE_UNHANDLED;
		}
		if (e->cur == 0) {
			return LE_NONE;
		}
		e->cur--;
		return LE_CHANGED;
	case MC_KEY_RIGHT:
	case MC_CTRL('F'):
		if (k.mods & (MC_MOD_SHIFT | MC_MOD_CTRL) && c == MC_KEY_RIGHT) {
			return LE_UNHANDLED;
		}
		if (e->cur >= e->len) {
			return LE_NONE;
		}
		e->cur++;
		return LE_CHANGED;
	case MC_KEY_HOME:
	case MC_CTRL('A'):
		if (k.mods && c == MC_KEY_HOME) {
			return LE_UNHANDLED;
		}
		e->cur = 0;
		return LE_CHANGED;
	case MC_KEY_END:
	case MC_CTRL('E'):
		if (k.mods && c == MC_KEY_END) {
			return LE_UNHANDLED;
		}
		e->cur = e->len;
		return LE_CHANGED;
	case MC_CTRL('U'):
	case 0x1b:
		le_clear(e);
		e->hpos = -1;
		return LE_CHANGED;
	case MC_CTRL('K'):
		e->buf[e->cur] = 0;
		e->len = e->cur;
		return LE_CHANGED;
	case MC_CTRL('W'): {
		uint16_t p = e->cur;

		while (p > 0 && e->buf[p - 1] == ' ') {
			p--;
		}
		while (p > 0 && e->buf[p - 1] != ' ') {
			p--;
		}
		if (p == e->cur) {
			return LE_NONE;
		}
		del_range(e, p, e->cur);
		return LE_CHANGED;
	}
	case MC_KEY_UP:
	case MC_KEY_DOWN:
		if (k.mods) {
			return LE_UNHANDLED;
		}
		hist_move(e, c == MC_KEY_UP ? -1 : 1);
		return LE_CHANGED;
	default:
		return LE_UNHANDLED;
	}
}
