/*
 * Line editor with history.
 *
 * Keys (struct mc_key):
 *   printable              insert at cursor
 *   Backspace (^H, DEL)    delete before cursor     Forward Del  delete at cursor
 *   Left/Right             move                     Home/^A, End/^E
 *   ^U                     kill whole line          ^K  kill to end of line
 *   ^W                     delete word before cursor
 *   Esc                    clear line
 *   Up/Down (no mods)      history (the in-progress line is kept and
 *                          restored when moving past the newest entry)
 *   Return (^M or ^J)      LE_SUBMIT; caller reads le->buf, then le_commit()
 *
 * History is a byte pool holding NUL-terminated strings oldest-first, at
 * most hmax entries; the oldest entries are evicted when it is full.
 */
#ifndef MACCON_LINEEDIT_H_
#define MACCON_LINEEDIT_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <maccon/keys.h>

enum le_result {
	LE_UNHANDLED = 0, /* key not consumed (caller may use it) */
	LE_NONE,          /* consumed, nothing changed */
	LE_CHANGED,       /* buffer or cursor changed: redraw */
	LE_SUBMIT,        /* Return pressed */
};

struct le {
	char *buf;       /* max + 1 bytes, always NUL terminated */
	char *stash;     /* max + 1 bytes, line saved while browsing history */
	uint16_t max;
	uint16_t len;
	uint16_t cur;
	char *hpool;
	size_t hsize;
	size_t hused;
	uint16_t hmax;
	uint16_t hcount;
	int hpos;        /* -1 = editing the new line, else history index */
};

void le_init(struct le *e, char *buf, char *stash, uint16_t max, char *hpool, size_t hsize,
	     uint16_t hmax);
enum le_result le_key(struct le *e, struct mc_key k);
/* Add the current line to the history (if non-empty and not a repeat of
 * the newest entry) and clear the editor. */
void le_commit(struct le *e);
void le_clear(struct le *e);
void le_set(struct le *e, const char *s);
/* History entry i, 0 = oldest; NULL if out of range. */
const char *le_hist(const struct le *e, int i);

#endif
