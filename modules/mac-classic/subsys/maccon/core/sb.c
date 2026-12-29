/* Scrollback ring + output terminal model, see maccon/sb.h */
#include <string.h>
#include <maccon/sb.h>

static inline uint8_t *slot(const struct sb *s, uint32_t abs)
{
	return s->mem + (size_t)(abs % s->cap) * ((size_t)s->cols + 1u);
}

static void mark(struct sb *s, uint32_t line, uint16_t col)
{
	if (s->dirty_line == SB_CLEAN || line < s->dirty_line) {
		s->dirty_line = line;
		s->dirty_col = col;
	} else if (line == s->dirty_line && col < s->dirty_col) {
		s->dirty_col = col;
	}
}

void sb_init(struct sb *s, void *mem, uint32_t cap, uint16_t cols)
{
	s->mem = mem;
	s->cap = cap < 2 ? 2 : cap;
	s->cols = cols;
	s->last = UINT32_MAX; /* so that the first line gets number 0 */
	sb_clear(s);
}

void sb_clear(struct sb *s)
{
	/* Keep the absolute numbering monotonic so viewers can detect it. */
	uint32_t next = s->last + 1u;

	s->first = s->last = next;
	s->col = 0;
	s->bell = false;
	slot(s, next)[0] = 0;
	s->dirty_line = next;
	s->dirty_col = 0;
}

static void newline(struct sb *s)
{
	s->last++;
	if (s->last - s->first >= s->cap) {
		s->first = s->last - s->cap + 1u;
	}
	slot(s, s->last)[0] = 0;
	s->col = 0;
	mark(s, s->last, 0);
}

static void put_printable(struct sb *s, char c)
{
	uint8_t *l;

	if (s->col >= s->cols) {
		newline(s);
	}
	l = slot(s, s->last);
	/* Pad with spaces if the cursor is beyond the end (after \t or \b). */
	while (l[0] < s->col) {
		l[1 + l[0]++] = ' ';
	}
	if (l[0] > s->col && l[1 + s->col] == (uint8_t)c) {
		s->col++; /* identical overwrite: not dirty */
		return;
	}
	l[1 + s->col] = (uint8_t)c;
	mark(s, s->last, s->col);
	s->col++;
	if (l[0] < s->col) {
		l[0] = (uint8_t)s->col;
	}
}

void sb_putc(struct sb *s, char c)
{
	switch (c) {
	case '\r':
		s->col = 0;
		break;
	case '\n':
		newline(s);
		break;
	case '\b':
		if (s->col > 0) {
			s->col--;
		}
		break;
	case '\t':
		do {
			put_printable(s, ' ');
		} while ((s->col & 7) && s->col < s->cols);
		break;
	case '\a':
		s->bell = true;
		break;
	default:
		if ((unsigned char)c >= 0x20 && (unsigned char)c < 0x7f) {
			put_printable(s, c);
		}
		break;
	}
}

void sb_write(struct sb *s, const char *p, size_t n)
{
	while (n--) {
		sb_putc(s, *p++);
	}
}

const char *sb_line(const struct sb *s, uint32_t abs, int *len)
{
	const uint8_t *l;

	if (abs < s->first || abs > s->last) {
		*len = 0;
		return NULL;
	}
	l = slot(s, abs);
	*len = l[0];
	return (const char *)l + 1;
}
