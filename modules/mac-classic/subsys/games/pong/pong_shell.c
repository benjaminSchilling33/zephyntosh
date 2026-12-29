/*
 * zpong runtime: shell command `zpong`, keyboard state from the Zephyr
 * input subsystem (ADB keyboard press/release events), the frame loop and
 * the screen hand-over (the same mechanism as `opencode`:
 * shell_mac_suspend(true) ... shell_mac_suspend(false)).
 *
 * Keys: left player W/S, right player Up/Down (or O/L). Space serves,
 * pauses and resumes, P pauses, Q, Esc or Cmd-Q quit to the shell.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>

#include <mac/mactext.h>
#include <mac/pong.h>
#include <mac/shell_mac.h>

#include "pong_draw.h"

/* held keys (bits) */
#define K_W     BIT(0)
#define K_S     BIT(1)
#define K_UP    BIT(2)
#define K_DOWN  BIT(3)
#define K_O     BIT(4)
#define K_L     BIT(5)
#define K_CMD_L BIT(6)
#define K_CMD_R BIT(7)

/* key presses for the game loop (bits) */
#define E_SPACE BIT(0)
#define E_PAUSE BIT(1)
#define E_QUIT  BIT(2)

static atomic_t held;
static atomic_t edges;
static volatile bool active;

/* Exported for tests in the emulator (read from memory by symbol). */
struct pong zpong_game;
struct zpong_stats {
	uint32_t frames;     /* frames drawn */
	uint32_t fps_frames; /* frame periods between the first and the last frame */
	uint32_t steps;      /* game steps (> frames if frames were late) */
	uint32_t late;       /* timer periods that passed without a frame */
	uint32_t ms;         /* from the first to the last frame */
	uint32_t busy_cyc;   /* hardware cycles in logic + drawing (incl. ISRs) */
	uint32_t max_cyc;    /* slowest frame */
} zpong_stats;

static void key_cb(struct input_event *evt, void *user_data)
{
	atomic_val_t bit = 0;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	switch (evt->code) {
	case INPUT_KEY_W: bit = K_W; break;
	case INPUT_KEY_S: bit = K_S; break;
	case INPUT_KEY_UP: bit = K_UP; break;
	case INPUT_KEY_DOWN: bit = K_DOWN; break;
	case INPUT_KEY_O: bit = K_O; break;
	case INPUT_KEY_L: bit = K_L; break;
	case INPUT_KEY_LEFTMETA: bit = K_CMD_L; break;
	case INPUT_KEY_RIGHTMETA: bit = K_CMD_R; break;
	default: break;
	}
	/* Command is tracked always, so Cmd-Q works right after the start. */
	if (bit != 0) {
		if (evt->value) {
			atomic_or(&held, bit);
		} else {
			atomic_and(&held, ~bit);
		}
	}
	if (!active || !evt->value) {
		return;
	}
	switch (evt->code) {
	case INPUT_KEY_SPACE:
		atomic_or(&edges, E_SPACE);
		break;
	case INPUT_KEY_P:
		atomic_or(&edges, E_PAUSE);
		break;
	case INPUT_KEY_Q: /* also Cmd-Q */
	case INPUT_KEY_ESC:
		atomic_or(&edges, E_QUIT);
		break;
	case INPUT_KEY_DOT: /* Cmd-. */
		if (atomic_get(&held) & (K_CMD_L | K_CMD_R)) {
			atomic_or(&edges, E_QUIT);
		}
		break;
	default:
		break;
	}
}

INPUT_CALLBACK_DEFINE(NULL, key_cb, NULL);

static bool demo; /* `zpong demo`: the computer plays sides without keys held */

static uint8_t game_input(const struct pong *g)
{
	atomic_val_t h = atomic_get(&held);
	uint8_t in = 0;

	if (h & K_W) {
		in |= PONG_IN_P1_UP;
	}
	if (h & K_S) {
		in |= PONG_IN_P1_DOWN;
	}
	if (h & (K_UP | K_O)) {
		in |= PONG_IN_P2_UP;
	}
	if (h & (K_DOWN | K_L)) {
		in |= PONG_IN_P2_DOWN;
	}
	if (demo) {
		if (!(in & (PONG_IN_P1_UP | PONG_IN_P1_DOWN))) {
			in |= pong_autopilot(g, 0);
		}
		if (!(in & (PONG_IN_P2_UP | PONG_IN_P2_DOWN))) {
			in |= pong_autopilot(g, 1);
		}
	}
	return in;
}

/* ------------------------------------------------------------ texts --- */

/* Text rows of the mactext grid inside the field (y = 1 + 10 * row) */
#define MSG_ROW1 9
#define MSG_ROW2 11

enum msg { MSG_NONE, MSG_READY, MSG_PAUSED, MSG_OVER };

/* Column span of the text currently shown on each message row */
static int msg_col[2], msg_len[2];

/*
 * Replace the text on message line i (0/1). Only the cells of the old and
 * new text are drawn (a whole text row would cost ~85 glyphs).
 */
static void msg_line(int i, const char *s)
{
	static const char blanks[] = "                                        ";
	int row = i == 0 ? MSG_ROW1 : MSG_ROW2;
	int len = MIN((int)strlen(s), (int)sizeof(blanks) - 1);
	int col = (MT_COLS - len) / 2;

	if (msg_len[i] > 0) {
		mt_put_str(row, msg_col[i], &blanks[sizeof(blanks) - 1 - msg_len[i]],
			   MT_ATTR_NORMAL);
	}
	if (len > 0) {
		mt_put_str(row, col, s, MT_ATTR_NORMAL);
	}
	msg_col[i] = col;
	msg_len[i] = len;
}

/* Kite must not be on the screen while this runs (text is not XOR). */
static void show_msg(enum msg m, const struct pong *g)
{
	char buf[48];
	const char *l1 = "", *l2 = "";

	switch (m) {
	case MSG_READY:
		if (g->last_scorer < 0) {
			l1 = "zpong - first to 11 wins";
		} else {
			snprintf(buf, sizeof(buf), "Point for player %d", g->last_scorer + 1);
			l1 = buf;
		}
		l2 = "Space serves the kite";
		break;
	case MSG_PAUSED:
		l1 = "Paused";
		l2 = "Space or P resumes, Q quits";
		break;
	case MSG_OVER:
		snprintf(buf, sizeof(buf), "Player %d wins %u:%u", g->winner + 1, g->score[0],
			 g->score[1]);
		l1 = buf;
		l2 = "Space to play again, Q/Esc to quit";
		break;
	default:
		break;
	}
	msg_line(0, l1);
	msg_line(1, l2);
	/* the text cells cover the net: put it back */
	pd_repair_rows(1 + MSG_ROW1 * MT_CELL_H, 1 + (MSG_ROW2 + 1) * MT_CELL_H, g->py);
}

static enum msg msg_for(const struct pong *g)
{
	switch (g->state) {
	case PONG_READY: return MSG_READY;
	case PONG_PAUSED: return MSG_PAUSED;
	case PONG_OVER: return MSG_OVER;
	default: return MSG_NONE;
	}
}

static void draw_labels(void)
{
	static const char *const r0 = "Up/Down (O/L)  P2";
	static const char *const r2 = "Q/Esc quit";

	mt_put_str(0, 0, "P1  W/S", MT_ATTR_NORMAL);
	mt_put_str(0, MT_COLS - (int)strlen(r0), r0, MT_ATTR_NORMAL);
	mt_put_str(2, 0, "Space serve/pause", MT_ATTR_NORMAL);
	mt_put_str(2, MT_COLS - (int)strlen(r2), r2, MT_ATTR_NORMAL);
}

/* ------------------------------------------------------------- loop --- */

static K_TIMER_DEFINE(frame_timer, NULL, NULL);

/* Kite box at x does not reach the byte column of either paddle. */
static bool clear_of_paddles(int x)
{
	return x >= PONG_PADDLE_X0 + PONG_PADDLE_W && x + PONG_KITE_W <= PONG_PADDLE_X1;
}

static void pong_loop(void)
{
	struct pong *g = &zpong_game;
	int16_t drawn_py[2] = {-1, -1};
	int drawn_score[2] = {-1, -1};
	enum msg drawn_msg = MSG_NONE;
	bool msg_valid = false;
	int kx = 0, ky = 0, kf = 0;
	bool kite_on = false;
	uint64_t t_first = 0, t_last = 0; /* hardware cycles, start of first/last frame */
	uint8_t frame_dir = 0;
	uint32_t idle = 0; /* frames in READY/OVER (demo: serve on its own) */

	pong_init(g, k_cycle_get_32() ^ 0x5a17e5u);
	zpong_stats = (struct zpong_stats){0};
	pd_init();
	pd_field();
	msg_len[0] = msg_len[1] = 0;
	draw_labels();
	atomic_clear(&edges);

	k_timer_start(&frame_timer, K_USEC(1000000 / CONFIG_MAC_PONG_FPS),
		      K_USEC(1000000 / CONFIG_MAC_PONG_FPS));
	for (;;) {
		uint32_t periods = k_timer_status_sync(&frame_timer);
		uint64_t now = k_cycle_get_64();
		uint32_t c0 = (uint32_t)now, cyc;
		atomic_val_t e = atomic_clear(&edges);
		uint8_t in = game_input(g);
		enum msg m;
		int f, nkx, nky;
		bool safe;

		if (e & E_QUIT) {
			break;
		}
		if (e & E_PAUSE) {
			pong_toggle_pause(g);
		}
		if (g->state == PONG_READY || g->state == PONG_OVER) {
			idle++;
		} else {
			idle = 0;
		}
		if (demo && idle >= (g->state == PONG_OVER ? 4u : 1u) * CONFIG_MAC_PONG_FPS) {
			e |= E_SPACE;
		}
		if (e & E_SPACE) {
			pong_space(g);
			idle = 0;
		}
		/* catch up after a late frame (at most 4 steps), draw once */
		if (periods > 1) {
			zpong_stats.late += periods - 1;
		}
		if (zpong_stats.frames == 0) {
			t_first = now;
		} else {
			zpong_stats.fps_frames += periods;
		}
		t_last = now;
		periods = CLAMP(periods, 1, 4);
		for (uint32_t i = 0; i < periods; i++) {
			(void)pong_step(g, in);
			zpong_stats.steps++;
		}

		/*
		 * The kite is XORed: pd_kite_move() takes it off and puts it
		 * on in one pass per scanline, so there is no moment without a
		 * kite (no flicker). Paddles, scores and text are not XOR: if
		 * they may touch a kite box (kite next to a paddle column,
		 * message change), take the kite off first.
		 */
		m = msg_for(g);
		if (g->vx < 0) {
			frame_dir = 2;
		} else if (g->vx > 0) {
			frame_dir = 0;
		}
		f = frame_dir + ((zpong_stats.frames >> 3) & 1);
		nkx = pong_kite_x(g);
		nky = pong_kite_y(g);
		safe = kite_on && msg_valid && m == drawn_msg && clear_of_paddles(kx) &&
		       clear_of_paddles(nkx);
		if (kite_on && !safe) {
			pd_kite_xor(kx, ky, kf);
			kite_on = false;
		}
		for (int p = 0; p < 2; p++) {
			if (drawn_py[p] != g->py[p]) {
				pd_paddle(p == 0 ? PONG_PADDLE_X0 : PONG_PADDLE_X1, drawn_py[p],
					  g->py[p]);
				drawn_py[p] = g->py[p];
			}
			if (drawn_score[p] != g->score[p]) {
				pd_score(p, g->score[p]); /* above the field: never under the kite */
				drawn_score[p] = g->score[p];
			}
		}
		if (!msg_valid || m != drawn_msg) {
			show_msg(m, g);
			drawn_msg = m;
			msg_valid = true;
		}
		if (!kite_on) {
			pd_kite_xor(nkx, nky, f);
		} else if (nkx != kx || nky != ky || f != kf) {
			pd_kite_move(kx, ky, kf, nkx, nky, f);
		}
		kx = nkx;
		ky = nky;
		kf = f;
		kite_on = true;

		zpong_stats.frames++;
		cyc = k_cycle_get_32() - c0;
		zpong_stats.busy_cyc += cyc;
		zpong_stats.max_cyc = MAX(zpong_stats.max_cyc, cyc);
	}
	k_timer_stop(&frame_timer);
	zpong_stats.ms = (uint32_t)k_cyc_to_ms_floor64(t_last - t_first);
}

/* frames drawn per second x 10, between the first and the last frame */
static uint32_t stats_fps10(void)
{
	const struct zpong_stats *s = &zpong_stats;

	return s->ms ? (uint32_t)((uint64_t)(s->frames - 1) * 10000u / s->ms) : 0;
}

/* full figures for the serial console (parsed by tests/e2e/snow_pong.py) */
static void stats_line(char *buf, size_t len)
{
	const struct zpong_stats *s = &zpong_stats;
	uint32_t fps10 = stats_fps10();
	uint32_t avg = s->frames ? (uint32_t)k_cyc_to_us_floor64(s->busy_cyc / s->frames) : 0;
	uint32_t max = (uint32_t)k_cyc_to_us_floor64(s->max_cyc);

	snprintf(buf, len,
		 "zpong: %u frames in %u ms = %u.%u fps, %u late, %u us/frame avg, %u max, "
		 "score %u:%u",
		 s->frames, s->ms, fps10 / 10, fps10 % 10, s->late, avg, max,
		 zpong_game.score[0], zpong_game.score[1]);
}

static int cmd_zpong(const struct shell *sh, size_t argc, char **argv)
{
	char buf[128];
	uint32_t busy, fps10;

	demo = argc > 1 && strcmp(argv[1], "demo") == 0;
	if (argc > 1 && !demo) {
		shell_error(sh, "usage: zpong [demo]");
		return -EINVAL;
	}
	if (sh != shell_backend_mac_get_ptr()) {
		shell_error(sh, "zpong runs on the Mac screen shell only");
		return -ENOTSUP;
	}
	shell_print(sh, demo ? "zpong demo: the computer plays both sides (keys take over), Q quits"
			     : "zpong: W/S vs Up/Down, Space serves, Q quits");
	k_msleep(100);
	shell_mac_suspend(true);
	mt_console_attach(false); /* no printk on the playing field */
	atomic_clear(&edges);
	active = true;
	pong_loop();
	active = false;
	stats_line(buf, sizeof(buf));
	printk("%s\n", buf); /* serial console only (screen detached) */
	shell_mac_suspend(false);
	/* short version on the 85-column screen */
	busy = zpong_stats.frames
		       ? (uint32_t)((uint64_t)zpong_stats.busy_cyc * 100u * CONFIG_MAC_PONG_FPS /
				    ((uint64_t)zpong_stats.frames * sys_clock_hw_cycles_per_sec()))
		       : 0;
	fps10 = stats_fps10();
	shell_print(sh, "zpong: score %u:%u, %u.%u fps (%u frames), %u%% of the frame time busy",
		    zpong_game.score[0], zpong_game.score[1], fps10 / 10, fps10 % 10,
		    zpong_stats.frames, busy);
	return 0;
}

SHELL_CMD_ARG_REGISTER(zpong, NULL,
		       "Two-player Pong with a Zephyr kite: zpong [demo]\n"
		       "P1 W/S, P2 Up/Down (O/L), Space serve/pause, P pause, Q/Esc/Cmd-Q quit.\n"
		       "demo: the computer plays every side whose keys are not held.",
		       cmd_zpong, 1, 1);
