/*
 * zweb core: the client side of the zwebproxy line protocol and the page
 * store (subsys/web/web_core.c). Portable C, no OS calls, unit-tested
 * (tests/web/core).
 *
 * The proxy (tools/webproxy/zwebproxy.py) answers every request with one
 * response; web_rx_feed() takes received bytes in chunks of any size and
 * reports what arrived:
 *
 *   OK <sid> <version>                        WEB_EV_HELLO
 *   P <pid> <nlines> <nlinks> <nbytes> <status>
 *   U <url>
 *   T <title>                                 WEB_EV_PAGE_START (page reset)
 *   <nlines text lines>                       WEB_EV_LINES (stored)
 *                                             WEB_EV_PAGE_DONE
 *   A <pid> <n> + label line + value line     WEB_EV_ASK
 *   M <text>                                  WEB_EV_MSG
 *   X <text>                                  WEB_EV_ERROR
 *
 * Page lines are stored NUL-terminated in one buffer with an offset table.
 * A line starting with WEB_HEADING (0x01) is a heading.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_WEB_H_
#define MAC_WEB_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WEB_URL_MAX   384
#define WEB_TITLE_MAX 128
#define WEB_MSG_MAX   200
#define WEB_SID_MAX   16
#define WEB_HDR_MAX   (WEB_URL_MAX + 8) /* longest non-page line kept */
#define WEB_HEADING   '\x01'

struct web_page {
	char *buf;            /* line storage */
	uint32_t cap;
	uint32_t used;
	uint32_t *off;        /* offset of line i in buf */
	uint16_t max_lines;
	uint16_t nlines;      /* lines stored so far */
	uint16_t total_lines; /* announced by the header */
	uint16_t nlinks;
	uint32_t total_bytes; /* announced body size */
	uint32_t rx_bytes;    /* body bytes received so far */
	uint32_t pid;
	uint16_t status;
	bool complete;        /* all announced lines received */
	bool overflow;        /* lines dropped (buffer or table full) */
	char url[WEB_URL_MAX];
	char title[WEB_TITLE_MAX];
};

enum web_ev {
	WEB_EV_NONE = 0,
	WEB_EV_HELLO,
	WEB_EV_PAGE_START,
	WEB_EV_LINES,
	WEB_EV_PAGE_DONE,
	WEB_EV_ASK,
	WEB_EV_MSG,
	WEB_EV_ERROR,
};

enum web_rx_state {
	WEB_RX_IDLE,   /* expecting a response line */
	WEB_RX_URL,    /* after P: expecting U */
	WEB_RX_TITLE,  /* expecting T */
	WEB_RX_BODY,   /* page lines */
	WEB_RX_ASK1,   /* after A: label line */
	WEB_RX_ASK2,   /* value line */
};

struct web_rx {
	enum web_rx_state st;
	char line[WEB_HDR_MAX];
	uint16_t len;
	bool body_line_open; /* a body line is being written into the page */
	bool drop;           /* current body line does not fit */
	uint16_t left;       /* body lines still to come */
	/* results of the last events */
	char sid[WEB_SID_MAX];
	char msg[WEB_MSG_MAX];      /* M / X text, ASK label */
	char value[WEB_URL_MAX];    /* ASK current value */
	uint32_t ask_pid;
	uint16_t ask_n;
	/* page header being received (copied into the page at T) */
	uint32_t p_pid;
	uint16_t p_lines, p_links, p_status;
	uint32_t p_bytes;
};

typedef void (*web_ev_cb)(void *ctx, enum web_ev ev);

void web_page_init(struct web_page *pg, char *buf, uint32_t cap, uint32_t *off,
		   uint16_t max_lines);
void web_page_reset(struct web_page *pg);
/* Line i of the page (NUL-terminated), or "" if out of range. */
const char *web_page_line(const struct web_page *pg, uint16_t i);

void web_rx_init(struct web_rx *rx);
/*
 * Parse n received bytes; calls cb for every event. Page lines go straight
 * into pg (which is reset at WEB_EV_PAGE_START). WEB_EV_LINES is reported
 * at most once per call, after the chunk (fewer callbacks while loading).
 */
void web_rx_feed(struct web_rx *rx, struct web_page *pg, const char *data, size_t n,
		 web_ev_cb cb, void *ctx);
/* true while a page body is being received */
bool web_rx_in_page(const struct web_rx *rx);

/*
 * Find text (case-insensitive) starting at line `from`, column `col`;
 * returns the line index or -1 and stores the match column in *mcol.
 */
int web_page_find(const struct web_page *pg, const char *needle, uint16_t from, int col,
		  int *mcol);

/*
 * Copy s into dst (size dstsz) for a protocol line: printable ASCII only,
 * control characters and newlines become spaces. Returns the length.
 */
size_t web_sanitize(char *dst, size_t dstsz, const char *s);

#endif /* MAC_WEB_H_ */
