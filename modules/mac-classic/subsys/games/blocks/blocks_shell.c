/*
 * zblocks runtime: shell command `zblocks`, keyboard state from the Zephyr
 * input subsystem (ADB keyboard press/release events), the 30 fps frame
 * loop with cell-level dirty redraw, and the screen hand-over (the same
 * mechanism as `opencode` and `zpong`: shell_mac_suspend(true/false)).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>

#include <mac/blocks.h>
#include <mac/mactext.h>
#include <mac/shell_mac.h>

#include "blocks_draw.h"

/* tests/e2e/snow_blocks.py reads the game state at these offsets (m68k) */
BUILD_ASSERT(sizeof(void *) != 4 || (offsetof(struct blk_game, board) == 38 &&
				      offsetof(struct blk_game, cur) == 246 &&
				      offsetof(struct blk_game, ai_stage) == 265),
	     "update tests/e2e/snow_blocks.py");

/* held keys (bits); several keys may map to one game input */
#define K_LEFT    BIT(0)
#define K_A       BIT(1)
#define K_RIGHT   BIT(2)
#define K_D       BIT(3)
#define K_DOWN    BIT(4)
#define K_S       BIT(5)
#define K_CMD_L   BIT(6)
#define K_CMD_R   BIT(7)

/* key presses for the game loop: BLK_IN_* bits plus these */
#define E_PAUSE   BIT(8)
#define E_QUIT    BIT(9)
#define E_SPACE   BIT(10)

static atomic_t held;
static atomic_t edges;
static volatile bool active;

/* Exported for tests in the emulator (read from memory by symbol). */
struct blk_game zblocks_game;
struct zblocks_stats {
	uint32_t frames;     /* frames drawn */
	uint32_t steps;      /* game steps (> frames if frames were late) */
	uint32_t late;       /* timer periods that passed without a frame */
	uint32_t ms;         /* from the first to the last frame */
	uint32_t busy_cyc;   /* hardware cycles in logic + drawing (incl. ISRs) */
	uint32_t max_cyc;    /* slowest frame */
	uint32_t cells;      /* well cells drawn */
	uint32_t max_cells;  /* most cells drawn in one frame */
	uint32_t redraws;    /* frames that drew anything */
	uint32_t ai_max_cyc; /* slowest autopilot call (demo; it plans once per piece) */
} zblocks_stats;
uint32_t zblocks_best; /* high score of this session */

static void key_cb(struct input_event *evt, void *user_data)
{
	atomic_val_t bit = 0, e = 0;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	switch (evt->code) {
	case INPUT_KEY_LEFT: bit = K_LEFT; e = BLK_IN_LEFT; break;
	case INPUT_KEY_A: bit = K_A; e = BLK_IN_LEFT; break;
	case INPUT_KEY_RIGHT: bit = K_RIGHT; e = BLK_IN_RIGHT; break;
	case INPUT_KEY_D: bit = K_D; e = BLK_IN_RIGHT; break;
	case INPUT_KEY_DOWN: bit = K_DOWN; e = BLK_IN_DOWN; break;
	case INPUT_KEY_S: bit = K_S; e = BLK_IN_DOWN; break;
	case INPUT_KEY_LEFTMETA: bit = K_CMD_L; break;
	case INPUT_KEY_RIGHTMETA: bit = K_CMD_R; break;
	case INPUT_KEY_UP:
	case INPUT_KEY_W:
	case INPUT_KEY_X: e = BLK_IN_ROT; break;
	case INPUT_KEY_Z: e = BLK_IN_ROTL; break;
	case INPUT_KEY_SPACE: e = BLK_IN_DROP | E_SPACE; break;
	case INPUT_KEY_C: e = BLK_IN_HOLD; break;
	case INPUT_KEY_P: e = E_PAUSE; break;
	case INPUT_KEY_Q: /* also Cmd-Q */
	case INPUT_KEY_ESC: e = E_QUIT; break;
	case INPUT_KEY_DOT: /* Cmd-. */
		if (atomic_get(&held) & (K_CMD_L | K_CMD_R)) {
			e = E_QUIT;
		}
		break;
	default:
		break;
	}
	/* held keys are tracked always, so Cmd-Q works right after the start */
	if (bit != 0) {
		if (evt->value) {
			atomic_or(&held, bit);
		} else {
			atomic_and(&held, ~bit);
		}
	}
	if (active && evt->value && e != 0) {
		atomic_or(&edges, e);
	}
}

INPUT_CALLBACK_DEFINE(NULL, key_cb, NULL);

static uint8_t held_input(void)
{
	atomic_val_t h = atomic_get(&held);
	uint8_t in = 0;

	if (h & (K_LEFT | K_A)) {
		in |= BLK_IN_LEFT;
	}
	if (h & (K_RIGHT | K_D)) {
		in |= BLK_IN_RIGHT;
	}
	if (h & (K_DOWN | K_S)) {
		in |= BLK_IN_DOWN;
	}
	return in;
}

static uint32_t game_rand(void)
{
	return sys_rand32_get();
}

static bool demo; /* `zblocks demo`: the computer plays */

/* ------------------------------------------------------------ panels --- */

/* Left panel (text columns 0..27) and right panel (57..84) never touch the well */
#define LCOL       1
#define RCOL       57
#define ROW_SCORE  6
#define ROW_MSG    19
#define MSG_LINES  3
#define MSG_W      26

#define NUM_COL    (LCOL + 8)
#define NUM_W      10
#define NUMS       5

static const char *const num_label[NUMS] = {"SCORE", "LINES", "LEVEL", "BEST", "PIECES"};

/*
 * What the panels show now. A glyph costs about 1 ms through mactext on the
 * 68000, so only the characters that changed are drawn.
 */
struct shown_text {
	char num[NUMS][NUM_W];
	char clears[MSG_W];
	uint32_t val[NUMS];
	uint16_t cleared[4];
	uint8_t next, hold, msg;
	bool valid;
};

/*
 * Decimal digits of v into buf[0..w-1], right-aligned (left = false) or
 * left-aligned, blank-filled. snprintf() costs milliseconds on the 68000.
 */
static void fmt_u(char *buf, int w, uint32_t v, bool left)
{
	char tmp[10];
	int n = 0;

	do {
		tmp[n++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v != 0 && n < (int)sizeof(tmp));
	n = MIN(n, w);
	memset(buf, ' ', (size_t)w);
	/* tmp[] holds the digits units first */
	for (int i = 0; i < n; i++) {
		if (left) {
			buf[i] = tmp[n - 1 - i];
		} else {
			buf[w - 1 - i] = tmp[i];
		}
	}
}

static void put_diff(int row, int col, const char *s, char *shown, int n)
{
	for (int i = 0; i < n; i++) {
		char c = s[i] != '\0' ? s[i] : ' ';

		if (shown[i] != c) {
			mt_put_cell(row, col + i, c, MT_ATTR_NORMAL);
			shown[i] = c;
		}
	}
}

static void draw_static_text(void)
{
	static const char *const help[][2] = {
		{"Left Right  A D", "move"},
		{"Up  W  X", "rotate"},
		{"Z", "rotate back"},
		{"Down  S", "soft drop"},
		{"Space", "hard drop"},
		{"C", "hold"},
		{"P", "pause"},
		{"Q  Esc  Cmd-Q", "quit"},
	};
	char buf[MT_COLS - RCOL + 1];

	mt_put_str(4, LCOL, "falling blocks for Zephyr", MT_ATTR_NORMAL);
	for (int i = 0; i < NUMS; i++) {
		mt_put_str(ROW_SCORE + 2 * i, LCOL, num_label[i], MT_ATTR_NORMAL);
	}
	mt_put_str(2, BD_BOX_X / MT_CELL_W - 1, "NEXT", MT_ATTR_NORMAL);
	mt_put_str(9, BD_BOX_X / MT_CELL_W - 1, "HOLD (C)", MT_ATTR_NORMAL);
	for (size_t i = 0; i < ARRAY_SIZE(help); i++) {
		snprintf(buf, sizeof(buf), "%-17s%s", help[i][0], help[i][1]);
		mt_put_str(18 + (int)i, RCOL, buf, MT_ATTR_NORMAL);
	}
	if (demo) {
		mt_put_str(28, RCOL, "DEMO - the Mac plays", MT_ATTR_INVERSE);
	}
}

enum msg { MSG_NONE, MSG_PAUSED, MSG_OVER, MSG_OVER_BEST };

/* message lines as shown (only changed characters are drawn) */
static char msg_shown[MSG_LINES][MSG_W];

static void draw_msg(enum msg m)
{
	static const char *const lines[][MSG_LINES] = {
		[MSG_NONE] = {"", "", ""},
		[MSG_PAUSED] = {"** PAUSED **", "P to resume, Q to quit", ""},
		[MSG_OVER] = {"** GAME OVER **", "Space to play again,", "Q to quit"},
		[MSG_OVER_BEST] = {"** GAME OVER - NEW BEST **", "Space to play again,", "Q to quit"},
	};
	char buf[MSG_W];

	for (int i = 0; i < MSG_LINES; i++) {
		size_t n = MIN(strlen(lines[m][i]), sizeof(buf));

		memset(buf, ' ', sizeof(buf));
		memcpy(buf, lines[m][i], n);
		put_diff(ROW_MSG + i, LCOL, buf, msg_shown[i], MSG_W);
	}
}

static void update_text(const struct blk_game *g, struct shown_text *t, enum msg m)
{
	const uint32_t v[NUMS] = {g->score, g->lines, g->level, zblocks_best, g->pieces};
	char buf[MSG_W];

	if (!t->valid) {
		/* the screen was cleared: blanks are on it */
		memset(t->num, ' ', sizeof(t->num));
		memset(t->clears, ' ', sizeof(t->clears));
		memset(msg_shown, ' ', sizeof(msg_shown));
	}
	for (int i = 0; i < NUMS; i++) {
		if (!t->valid || t->val[i] != v[i]) {
			fmt_u(buf, NUM_W, v[i], false);
			put_diff(ROW_SCORE + 2 * i, NUM_COL, buf, t->num[i], NUM_W);
			t->val[i] = v[i];
		}
	}
	if (!t->valid || memcmp(t->cleared, g->cleared, sizeof(t->cleared)) != 0) {
		/* "1x0    2x0    3x0    4x0" */
		memset(buf, ' ', sizeof(buf));
		for (int i = 0; i < 4; i++) {
			buf[7 * i] = (char)('1' + i);
			buf[7 * i + 1] = 'x';
			fmt_u(&buf[7 * i + 2], i < 3 ? 4 : 3, g->cleared[i], true);
		}
		put_diff(ROW_SCORE + 2 * NUMS, LCOL, buf, t->clears, MSG_W);
		memcpy(t->cleared, g->cleared, sizeof(t->cleared));
	}
	if (!t->valid || t->next != g->next) {
		bd_preview(BD_NEXT_Y, g->next);
		t->next = g->next;
	}
	if (!t->valid || t->hold != g->hold) {
		bd_preview(BD_HOLD_Y, g->hold);
		t->hold = g->hold;
	}
	if (!t->valid || t->msg != m) {
		draw_msg(m);
		t->msg = (uint8_t)m;
	}
	t->valid = true;
}

/* ------------------------------------------------------------- well --- */

/* What each well cell shows on the screen now (BD_PAT_*) */
static uint8_t shown[BLK_H][BLK_W];

/*
 * Draw the cells whose pattern changed; returns the number drawn. Rows
 * r0..r1 (inclusive) are compared: the whole well after a lock, a clear or
 * a state change, else only the rows of the piece and its ghost before and
 * after the move.
 */
static uint32_t update_well(const struct blk_game *g, int r0, int r1)
{
	int8_t pr[4], pc[4];
	int n = 0, gy = 0;
	uint32_t drawn = 0;
	bool hide = g->state == BLK_PAUSED;
	bool over = g->state == BLK_OVER;
	bool flash_on = ((g->anim >> 1) & 1) != 0;

	if (g->state == BLK_PLAY && g->cur != 0) {
		n = blk_cells(blk_shapes[g->cur - 1][g->rot], pr, pc);
		gy = blk_ghost_y(g);
	}
	for (int r = MAX(r0, 0); r <= MIN(r1, BLK_H - 1); r++) {
		uint8_t want[BLK_W];
		bool full = (g->clear_mask >> r) & 1;

		for (int c = 0; c < BLK_W; c++) {
			uint8_t v = hide ? BD_PAT_EMPTY : g->board[r][c];

			if (over && v != BD_PAT_EMPTY) {
				v = BD_PAT_DEAD;
			} else if (full && g->state == BLK_CLEARING && flash_on) {
				v = BD_PAT_FLASH;
			}
			want[c] = v;
		}
		for (int i = 0; i < n; i++) {
			if (gy + pr[i] == r && want[g->px + pc[i]] == BD_PAT_EMPTY) {
				want[g->px + pc[i]] = BD_PAT_GHOST;
			}
		}
		for (int i = 0; i < n; i++) {
			if (g->py + pr[i] == r) {
				want[g->px + pc[i]] = g->cur;
			}
		}
		for (int c = 0; c < BLK_W; c++) {
			if (shown[r][c] != want[c]) {
				bd_cell(c, r, want[c]);
				shown[r][c] = want[c];
				drawn++;
			}
		}
	}
	return drawn;
}

/* ------------------------------------------------------------- loop --- */

static K_TIMER_DEFINE(frame_timer, NULL, NULL);

static enum msg msg_for(const struct blk_game *g, bool new_best)
{
	switch (g->state) {
	case BLK_PAUSED: return MSG_PAUSED;
	case BLK_OVER: return new_best ? MSG_OVER_BEST : MSG_OVER;
	default: return MSG_NONE;
	}
}

static void blocks_loop(void)
{
	struct blk_game *g = &zblocks_game;
	struct shown_text text = {0};
	uint32_t drawn_version;
	uint8_t pending_ev = 0, drawn_state = 0xFF;
	int drawn_py = 0, drawn_gy = 0;
	uint64_t t_first = 0, t_last = 0;
	uint32_t over_frames = 0, frame_no = 0;
	bool new_best = false;

	blk_init(g, game_rand);
	zblocks_stats = (struct zblocks_stats){0};
	bd_init();
	bd_screen();
	memset(shown, BD_PAT_EMPTY, sizeof(shown));
	draw_static_text();
	drawn_version = g->version - 1;
	atomic_clear(&edges);

	k_timer_start(&frame_timer, K_USEC(1000000 / CONFIG_MAC_BLOCKS_FPS),
		      K_USEC(1000000 / CONFIG_MAC_BLOCKS_FPS));
	for (;;) {
		uint32_t periods = k_timer_status_sync(&frame_timer);
		uint64_t now = k_cycle_get_64();
		uint32_t c0 = (uint32_t)now, cyc, cells = 0;
		atomic_val_t e = atomic_clear(&edges);
		uint8_t in_held = demo ? 0 : held_input();
		uint8_t in_press = demo ? 0 : (uint8_t)(e & 0x7F);

		if (e & E_QUIT) {
			break;
		}
		if (e & E_PAUSE) {
			blk_toggle_pause(g);
		}
		if (g->state == BLK_OVER) {
			over_frames++;
			if ((e & E_SPACE) || (demo && over_frames > 3u * CONFIG_MAC_BLOCKS_FPS)) {
				blk_init(g, game_rand);
				new_best = false;
				over_frames = 0;
				in_press = 0; /* this Space only restarts */
			}
		}
		if (demo) {
			uint32_t a0 = k_cycle_get_32();

			/* plans every frame, presses a key every second frame */
			in_press = blk_autopilot(g);
			if (frame_no & 1) {
				in_press = 0;
			}
			zblocks_stats.ai_max_cyc = MAX(zblocks_stats.ai_max_cyc, k_cycle_get_32() - a0);
		}
		frame_no++;

		if (periods > 1) {
			zblocks_stats.late += periods - 1;
		}
		if (zblocks_stats.frames == 0) {
			t_first = now;
		}
		t_last = now;
		/* catch up after a late frame (at most 4 steps); presses act once */
		periods = CLAMP(periods, 1, 4);
		for (uint32_t i = 0; i < periods; i++) {
			uint8_t ev = blk_step(g, in_held, i == 0 ? in_press : 0);

			pending_ev |= ev;

			zblocks_stats.steps++;
			if ((ev & BLK_EV_OVER) && g->score > zblocks_best) {
				zblocks_best = g->score;
				new_best = true;
			}
		}

		if (g->version != drawn_version) {
			int gy = g->cur ? blk_ghost_y(g) : 0;

			if ((pending_ev & ~BLK_EV_MOVE) || g->state != BLK_PLAY ||
			    g->state != drawn_state) {
				cells = update_well(g, 0, BLK_H - 1);
			} else {
				/* only the piece moved (box rows py..py+3, ghost gy..gy+3) */
				int lo = MIN(MIN(drawn_py, drawn_gy), MIN(g->py, gy));
				int hi = MAX(MAX(drawn_py, drawn_gy), MAX(g->py, gy)) + 3;

				cells = update_well(g, lo, hi);
			}
			drawn_py = g->py;
			drawn_gy = gy;
			drawn_state = g->state;
			pending_ev = 0;
			update_text(g, &text, msg_for(g, new_best));
			drawn_version = g->version;
			zblocks_stats.redraws++;
		}

		zblocks_stats.frames++;
		zblocks_stats.cells += cells;
		zblocks_stats.max_cells = MAX(zblocks_stats.max_cells, cells);
		cyc = k_cycle_get_32() - c0;
		zblocks_stats.busy_cyc += cyc;
		zblocks_stats.max_cyc = MAX(zblocks_stats.max_cyc, cyc);
	}
	k_timer_stop(&frame_timer);
	zblocks_stats.ms = (uint32_t)k_cyc_to_ms_floor64(t_last - t_first);
	if (g->score > zblocks_best) {
		zblocks_best = g->score;
	}
}

static uint32_t stats_fps10(void)
{
	const struct zblocks_stats *s = &zblocks_stats;

	return s->ms ? (uint32_t)((uint64_t)(s->frames - 1) * 10000u / s->ms) : 0;
}

/* full figures for the serial console (parsed by tests/e2e/snow_blocks.py) */
static void stats_line(char *buf, size_t len)
{
	const struct zblocks_stats *s = &zblocks_stats;
	uint32_t fps10 = stats_fps10();
	uint32_t avg = s->frames ? (uint32_t)k_cyc_to_us_floor64(s->busy_cyc / s->frames) : 0;
	uint32_t max = (uint32_t)k_cyc_to_us_floor64(s->max_cyc);

	snprintf(buf, len,
		 "zblocks: %u frames in %u ms = %u.%u fps, %u late, %u us/frame avg, %u max, "
		 "%u cells max, ai %u us max, score %u lines %u level %u",
		 s->frames, s->ms, fps10 / 10, fps10 % 10, s->late, avg, max, s->max_cells,
		 (uint32_t)k_cyc_to_us_floor64(s->ai_max_cyc),
		 zblocks_game.score, zblocks_game.lines, zblocks_game.level);
}

static int cmd_zblocks(const struct shell *sh, size_t argc, char **argv)
{
	char buf[160];
	uint32_t busy, fps10;

	demo = argc > 1 && strcmp(argv[1], "demo") == 0;
	if (argc > 1 && !demo) {
		shell_error(sh, "usage: zblocks [demo]");
		return -EINVAL;
	}
	if (sh != shell_backend_mac_get_ptr()) {
		shell_error(sh, "zblocks runs on the Mac screen shell only");
		return -ENOTSUP;
	}
	shell_print(sh, demo ? "zblocks demo: the computer plays, Q quits"
			     : "zblocks: arrows move/rotate, Space drops, Q quits");
	k_msleep(100);
	shell_mac_suspend(true);
	mt_console_attach(false); /* no printk on the playing field */
	atomic_clear(&edges);
	active = true;
	blocks_loop();
	active = false;
	stats_line(buf, sizeof(buf));
	printk("%s\n", buf); /* serial console only (screen detached) */
	shell_mac_suspend(false);
	busy = zblocks_stats.frames
		       ? (uint32_t)((uint64_t)zblocks_stats.busy_cyc * 100u * CONFIG_MAC_BLOCKS_FPS /
				    ((uint64_t)zblocks_stats.frames * sys_clock_hw_cycles_per_sec()))
		       : 0;
	fps10 = stats_fps10();
	shell_print(sh, "zblocks: score %u, %u lines, level %u, best %u",
		    zblocks_game.score, zblocks_game.lines, zblocks_game.level, zblocks_best);
	shell_print(sh, "zblocks: %u.%u fps (%u frames), %u%% of the frame time busy",
		    fps10 / 10, fps10 % 10, zblocks_stats.frames, busy);
	return 0;
}

SHELL_CMD_ARG_REGISTER(zblocks, NULL,
		       "Falling-block puzzle: zblocks [demo]\n"
		       "Left/Right (A/D) move, Up/W/X rotate, Z rotate back, Down/S soft drop,\n"
		       "Space hard drop, C hold, P pause, Q/Esc/Cmd-Q quit.\n"
		       "demo: the computer plays.",
		       cmd_zblocks, 1, 1);
