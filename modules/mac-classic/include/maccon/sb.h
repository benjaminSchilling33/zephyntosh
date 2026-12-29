/*
 * Scrollback ring + output terminal model.
 *
 * A fixed-size ring of `cap` lines, each `cols` characters wide (plus one
 * length byte), so the memory need is cap * (cols + 1) bytes; e.g. 2000
 * lines x 86 B = 172 KB, which fits a 4 MB Macintosh comfortably.
 *
 * Lines are addressed by absolute, monotonically increasing numbers;
 * sb->first .. sb->last are present, sb->last is the line the cursor is
 * on. When the ring is full the oldest line is dropped.
 *
 * Byte semantics (input is already ASCII-sanitized by the telnet filter):
 *   printable  stored at the cursor; at column `cols` the line soft-wraps
 *              first (deferred wrap, like a VT100: exactly `cols`
 *              characters followed by CR LF do not produce an empty line)
 *   \r         column 0          \n  new line, column 0
 *   \b         column - 1        \t  spaces up to the next multiple of 8
 *   \a         sets sb->bell     everything else is ignored
 *
 * Dirty tracking for renderers: sb->dirty_line/dirty_col is the earliest
 * position changed since the last sb_clean(); every line after dirty_line
 * is new/changed as well. SB_CLEAN means nothing changed.
 */
#ifndef MACCON_SB_H_
#define MACCON_SB_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define SB_CLEAN UINT32_MAX

struct sb {
	uint8_t *mem;
	uint32_t cap;      /* lines in the ring */
	uint16_t cols;     /* chars per line */
	uint16_t col;      /* cursor column in line `last` (0..cols) */
	uint32_t first;    /* oldest line still stored */
	uint32_t last;     /* current line */
	uint32_t dirty_line;
	uint16_t dirty_col;
	bool bell;
};

#define SB_MEM_SIZE(cap, cols) ((size_t)(cap) * ((size_t)(cols) + 1u))

/* mem must hold SB_MEM_SIZE(cap, cols) bytes; cap >= 2. */
void sb_init(struct sb *s, void *mem, uint32_t cap, uint16_t cols);
void sb_clear(struct sb *s);
void sb_putc(struct sb *s, char c);
void sb_write(struct sb *s, const char *p, size_t n);
/* Text of line `abs` (not NUL terminated); returns NULL if not stored. */
const char *sb_line(const struct sb *s, uint32_t abs, int *len);
static inline uint32_t sb_count(const struct sb *s)
{
	return s->last - s->first + 1u;
}
static inline void sb_clean(struct sb *s)
{
	s->dirty_line = SB_CLEAN;
	s->dirty_col = 0;
}

#endif
