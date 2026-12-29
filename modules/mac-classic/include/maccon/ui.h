/*
 * maccon user interface: ties the terminal backend, the scrollback model,
 * the line editor and the macterm protocol conventions together. Pure C,
 * no OS dependencies; the application feeds it keys and server data and
 * provides callbacks for sending and connection control.
 *
 * GRID layout (rows R, cols C; 85x34 on the Mac):
 *   row 0             status bar (inverse)
 *   rows 1..R-4       output / scrollback viewport (R-4 = 30 rows)
 *   row R-3           separator rule
 *   rows R-2..R-1     input line ("> " + text, horizontal scrolling)
 *
 * STREAM mode: server text is printed verbatim, the input line is echoed
 * after the server's "> " prompt and repainted around incoming output.
 *
 * macterm conventions used:
 *   - the prompt is "\r\n> " with no trailing newline; a "> " line that
 *     ends a received chunk means the server is idle (status "ready"),
 *     sending a line makes it "busy";
 *   - after the first prompt "/width W" and "/rows R" are sent (autosize)
 *     and their replies (up to and including the next prompt each) are
 *     hidden;
 *   - "session : <id>", "Resumed <id>", "Next prompt starts a new
 *     session." update the session shown in the status bar;
 *   - lines are sent as ASCII + CR LF; cancel is the single byte 0x03;
 *   - lines typed at a "Password:" prompt are not echoed nor stored.
 */
#ifndef MACCON_UI_H_
#define MACCON_UI_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <maccon/term.h>
#include <maccon/sb.h>
#include <maccon/lineedit.h>
#include <maccon/keys.h>

enum ui_action {
	UI_ACT_RECONNECT,  /* Cmd-R */
	UI_ACT_DISCONNECT, /* Cmd-K */
	UI_ACT_QUIT_SENT,  /* user sent /quit: do not auto-reconnect */
	UI_ACT_EXIT,       /* Cmd-Q: leave maccon (back to the shell) */
};

struct ui_cb {
	/* Send bytes to the server (only called while connected). */
	void (*send)(void *ctx, const uint8_t *buf, size_t n);
	/* A ':' command the UI does not handle itself (line without ':'). */
	void (*local_cmd)(void *ctx, const char *cmd);
	void (*action)(void *ctx, enum ui_action a);
	void *ctx;
};

struct ui_mem {
	void *sb;             /* SB_MEM_SIZE(sb_lines, term cols) bytes */
	uint32_t sb_lines;
	char *line;           /* line_max + 1 */
	char *stash;          /* line_max + 1 */
	char *shown;          /* line_max + 1 (stream echo state) */
	uint16_t line_max;
	char *hist;           /* history pool */
	size_t hist_size;
	uint16_t hist_max;
	char *shadow;         /* rows * cols bytes (GRID only, else NULL) */
};

#define UI_STATE_LEN 16
#define UI_HOST_LEN  48
#define UI_INFO_LEN  32
#define UI_SES_LEN   40
#define UI_SLINE_LEN 96

struct ui {
	struct term *t;
	struct ui_cb cb;
	struct sb sb;
	struct le le;
	bool grid;
	bool connected;
	bool server_echo;
	bool busy;
	bool autosize;
	bool autosize_pending; /* send /width,/rows at the next prompt */
	uint8_t suppress;      /* hide output until this many prompts seen */
	uint16_t suppress_bytes;
	uint16_t width_margin;
	/* status */
	char state[UI_STATE_LEN];
	char host[UI_HOST_LEN];
	char info[UI_INFO_LEN];
	char session[UI_SES_LEN];
	/* traffic of the current connection */
	uint32_t tx_bytes, rx_bytes;
	bool tx_on, rx_on;     /* activity in the last few hundred ms */
	/* current server line (for prompt/session detection) */
	char sline[UI_SLINE_LEN];
	uint8_t slen;
	/* grid layout */
	int out_top, out_bottom, out_rows, sep_row, in_top, in_rows;
	char *shadow;
	uint8_t rattr[64];     /* attribute of each painted row */
	uint64_t dirty_rows;
	uint32_t view;         /* lines scrolled back, 0 = live */
	uint32_t view_new;     /* lines received while scrolled back */
	uint32_t drawn_bottom; /* abs line drawn at the bottom output row */
	bool full_redraw;
	uint16_t hscroll;
	/* stream mode */
	char *shown;
	uint16_t shown_len, shown_cur;
	bool stream_bol;       /* last byte written to the stream was \n */
};

void ui_init(struct ui *u, struct term *t, const struct ui_cb *cb, const struct ui_mem *m);
/* Width/rows that will be sent with /width and /rows. */
int ui_server_width(const struct ui *u);
int ui_server_rows(const struct ui *u);
void ui_set_autosize(struct ui *u, bool on, uint16_t width_margin);

void ui_key(struct ui *u, struct mc_key k);
/* ASCII-sanitized data from the server (telnet already stripped). */
void ui_server_data(struct ui *u, const char *d, size_t n);
void ui_connected(struct ui *u, bool on);
void ui_set_server_echo(struct ui *u, bool on);
/* Status bar fields (NULL = unchanged). */
void ui_set_status(struct ui *u, const char *state, const char *host, const char *info);
/* Traffic indicator in the status bar: byte totals and TX/RX activity. */
void ui_set_traffic(struct ui *u, uint32_t tx_bytes, uint32_t rx_bytes, bool tx_on, bool rx_on);
/* Local message: printed on its own line as "[text]". */
void ui_msg(struct ui *u, const char *text);
void ui_clear(struct ui *u);
void ui_redraw(struct ui *u);
/* Paint pending changes. Call after each batch of input/output. */
void ui_flush(struct ui *u);

/* Scrollback control (also bound to keys). */
void ui_scroll(struct ui *u, int lines); /* > 0 = back in history */
void ui_scroll_live(struct ui *u);

#endif
