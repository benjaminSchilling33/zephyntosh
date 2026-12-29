/*
 * zweb core: zwebproxy protocol parser and page store (see <mac/web.h>).
 * No OS dependencies, no heap.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>

#include <mac/web.h>

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

void web_page_init(struct web_page *pg, char *buf, uint32_t cap, uint32_t *off,
		   uint16_t max_lines)
{
	memset(pg, 0, sizeof(*pg));
	pg->buf = buf;
	pg->cap = cap;
	pg->off = off;
	pg->max_lines = max_lines;
	pg->complete = true;
}

void web_page_reset(struct web_page *pg)
{
	pg->used = 0;
	pg->nlines = 0;
	pg->total_lines = 0;
	pg->nlinks = 0;
	pg->total_bytes = 0;
	pg->rx_bytes = 0;
	pg->pid = 0;
	pg->status = 0;
	pg->complete = false;
	pg->overflow = false;
	pg->url[0] = '\0';
	pg->title[0] = '\0';
}

const char *web_page_line(const struct web_page *pg, uint16_t i)
{
	if (i >= pg->nlines) {
		return "";
	}
	return pg->buf + pg->off[i];
}

void web_rx_init(struct web_rx *rx)
{
	memset(rx, 0, sizeof(*rx));
	rx->st = WEB_RX_IDLE;
}

bool web_rx_in_page(const struct web_rx *rx)
{
	return rx->st == WEB_RX_URL || rx->st == WEB_RX_TITLE || rx->st == WEB_RX_BODY;
}

size_t web_sanitize(char *dst, size_t dstsz, const char *s)
{
	size_t n = 0;

	if (dstsz == 0) {
		return 0;
	}
	for (; *s && n + 1 < dstsz; s++) {
		unsigned char c = (unsigned char)*s;

		dst[n++] = (c < 0x20 || c > 0x7e) ? ' ' : (char)c;
	}
	dst[n] = '\0';
	return n;
}

static void copy_str(char *dst, size_t dstsz, const char *s)
{
	(void)web_sanitize(dst, dstsz, s);
}

/* "123 45 ..." -> next unsigned number; *p advanced past it */
static uint32_t next_num(const char **p)
{
	const char *s = *p;
	uint32_t v = 0;

	while (*s == ' ') {
		s++;
	}
	while (*s >= '0' && *s <= '9') {
		v = v * 10u + (uint32_t)(*s - '0');
		s++;
	}
	*p = s;
	return v;
}

/* A complete non-body line in rx->line. */
static void control_line(struct web_rx *rx, struct web_page *pg, web_ev_cb cb, void *ctx)
{
	const char *l = rx->line;
	const char *arg = (rx->len >= 2 && l[1] == ' ') ? l + 2 : (rx->len >= 1 ? l + 1 : l);

	switch (rx->st) {
	case WEB_RX_URL:
		/* U <url>; tolerate a missing U line */
		copy_str(rx->value, sizeof(rx->value), l[0] == 'U' ? arg : "");
		rx->st = WEB_RX_TITLE;
		if (l[0] == 'U') {
			return;
		}
		__attribute__((fallthrough));
	case WEB_RX_TITLE:
		web_page_reset(pg);
		pg->pid = rx->p_pid;
		pg->total_lines = rx->p_lines;
		pg->nlinks = rx->p_links;
		pg->total_bytes = rx->p_bytes;
		pg->status = rx->p_status;
		copy_str(pg->url, sizeof(pg->url), rx->value);
		copy_str(pg->title, sizeof(pg->title), l[0] == 'T' ? arg : "");
		rx->left = rx->p_lines;
		rx->st = WEB_RX_BODY;
		if (cb) {
			cb(ctx, WEB_EV_PAGE_START);
		}
		if (rx->left == 0) {
			pg->complete = true;
			rx->st = WEB_RX_IDLE;
			if (cb) {
				cb(ctx, WEB_EV_PAGE_DONE);
			}
		}
		return;
	case WEB_RX_ASK1:
		copy_str(rx->msg, sizeof(rx->msg), l);
		rx->st = WEB_RX_ASK2;
		return;
	case WEB_RX_ASK2:
		copy_str(rx->value, sizeof(rx->value), l);
		rx->st = WEB_RX_IDLE;
		if (cb) {
			cb(ctx, WEB_EV_ASK);
		}
		return;
	default:
		break;
	}

	/* WEB_RX_IDLE: a response line */
	if (l[0] == 'O' && l[1] == 'K') {
		const char *s = l + 2;
		size_t n = 0;

		while (*s == ' ') {
			s++;
		}
		while (*s && *s != ' ' && n + 1 < sizeof(rx->sid)) {
			rx->sid[n++] = *s++;
		}
		rx->sid[n] = '\0';
		if (cb) {
			cb(ctx, WEB_EV_HELLO);
		}
	} else if (l[0] == 'P' && l[1] == ' ') {
		const char *s = l + 1;

		uint32_t v;

		rx->p_pid = next_num(&s);
		v = next_num(&s); /* (not inside MIN(): it evaluates twice) */
		rx->p_lines = (uint16_t)MIN(v, 65535u);
		v = next_num(&s);
		rx->p_links = (uint16_t)MIN(v, 65535u);
		rx->p_bytes = next_num(&s);
		rx->p_status = (uint16_t)next_num(&s);
		rx->value[0] = '\0';
		rx->st = WEB_RX_URL;
	} else if (l[0] == 'A' && l[1] == ' ') {
		const char *s = l + 1;

		rx->ask_pid = next_num(&s);
		rx->ask_n = (uint16_t)next_num(&s);
		rx->st = WEB_RX_ASK1;
	} else if (l[0] == 'M' || l[0] == 'X') {
		copy_str(rx->msg, sizeof(rx->msg), arg);
		if (cb) {
			cb(ctx, l[0] == 'M' ? WEB_EV_MSG : WEB_EV_ERROR);
		}
	}
	/* anything else (telnet noise, empty lines) is ignored */
}

/* Start a body line in the page store. */
static void body_begin(struct web_rx *rx, struct web_page *pg)
{
	rx->body_line_open = true;
	rx->drop = pg->nlines >= pg->max_lines || pg->used + 1 > pg->cap;
	if (!rx->drop) {
		pg->off[pg->nlines] = pg->used;
	} else {
		pg->overflow = true;
	}
}

static void body_end(struct web_rx *rx, struct web_page *pg)
{
	if (!rx->drop) {
		pg->buf[pg->used++] = '\0';
		pg->nlines++;
	}
	rx->body_line_open = false;
	rx->left--;
}

void web_rx_feed(struct web_rx *rx, struct web_page *pg, const char *data, size_t n,
		 web_ev_cb cb, void *ctx)
{
	bool lines = false;

	for (size_t i = 0; i < n; i++) {
		char c = data[i];

		if (rx->st == WEB_RX_BODY) {
			pg->rx_bytes++;
			if (!rx->body_line_open) {
				body_begin(rx, pg);
			}
			if (c == '\n') {
				body_end(rx, pg);
				lines = true;
				if (rx->left == 0) {
					pg->complete = true;
					rx->st = WEB_RX_IDLE;
					if (cb) {
						cb(ctx, WEB_EV_LINES);
						cb(ctx, WEB_EV_PAGE_DONE);
					}
					lines = false;
				}
				continue;
			}
			if (c == '\r') {
				continue;
			}
			if (!rx->drop) {
				/* keep one NUL free; leave room for the terminator */
				if (pg->used + 2 > pg->cap) {
					rx->drop = true;
					pg->overflow = true;
					/* terminate what we have as this line */
					pg->buf[pg->used++] = '\0';
					pg->nlines++;
					continue;
				}
				unsigned char u = (unsigned char)c;

				if ((u < 0x20 && !(u == 0x01 && pg->used == pg->off[pg->nlines])) ||
				    u > 0x7e) {
					c = u > 0x7e ? '?' : ' ';
				}
				pg->buf[pg->used++] = c;
			}
			continue;
		}
		if (c == '\r') {
			continue;
		}
		if (c == '\n') {
			rx->line[rx->len] = '\0';
			control_line(rx, pg, cb, ctx);
			rx->len = 0;
			continue;
		}
		if (rx->len + 1 < sizeof(rx->line)) {
			rx->line[rx->len++] = c;
		}
	}
	if (lines && cb) {
		cb(ctx, WEB_EV_LINES);
	}
}

static char lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

int web_page_find(const struct web_page *pg, const char *needle, uint16_t from, int col,
		  int *mcol)
{
	size_t nl = strlen(needle);

	if (nl == 0) {
		return -1;
	}
	for (uint32_t i = from; i < pg->nlines; i++) {
		const char *l = web_page_line(pg, (uint16_t)i);
		size_t ll = strlen(l);
		size_t start = (i == from && col > 0) ? (size_t)col : 0;

		for (size_t k = start; k + nl <= ll; k++) {
			size_t j = 0;

			while (j < nl && lower(l[k + j]) == lower(needle[j])) {
				j++;
			}
			if (j == nl) {
				*mcol = (int)k;
				return (int)i;
			}
		}
	}
	return -1;
}
