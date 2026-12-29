/*
 * zsnake runtime: shell command `zsnake`, keyboard input from the Zephyr
 * input subsystem (ADB keyboard press events), the tick loop and the screen
 * hand-over (the same mechanism as `opencode` and `zpong`:
 * shell_mac_suspend(true) ... shell_mac_suspend(false)).
 *
 * Keys: arrows or WASD steer, Space starts/pauses, P pauses, Q, Esc or
 * Cmd-Q quit to the shell.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>

#include <mac/mactext.h>
#include <mac/shell_mac.h>
#include <mac/snake.h>

#include "snake_draw.h"

/* key presses for the game loop (bits) */
#define E_SPACE BIT(0)
#define E_PAUSE BIT(1)
#define E_QUIT  BIT(2)

static atomic_t edges;
static atomic_t cmd_held;
static volatile bool active;

/* arrow/WASD presses in order (several may come within one step) */
K_MSGQ_DEFINE(turn_q, 1, 8, 1);

/* Exported for tests in the emulator (read from memory by symbol). */
struct snake zsnake_game;
struct zsnake_stats {
	uint32_t steps;      /* snake steps drawn */
	uint32_t wakes;      /* tick wake-ups */
	uint32_t ticks;      /* tick periods from the first to the last wake-up */
	uint32_t late;       /* tick periods that passed without a wake-up */
	uint32_t ms;         /* from the first to the last wake-up */
	uint32_t busy_cyc;   /* hardware cycles in all wake-ups (logic + drawing, incl. ISRs) */
	uint32_t step_cyc;   /* ... in wake-ups with a step */
	uint32_t max_cyc;    /* slowest wake-up with a step */
	uint32_t games;      /* games started */
	uint32_t logic_cyc;  /* ... of that in snake_tick() (step, autopilot, food) */
	uint32_t draw_cyc;   /* ... of that in draw_step() (cells) */
} zsnake_stats;

static void key_cb(struct input_event *evt, void *user_data)
{
	int8_t dir = -1;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	if (evt->code == INPUT_KEY_LEFTMETA || evt->code == INPUT_KEY_RIGHTMETA) {
		atomic_set(&cmd_held, evt->value ? 1 : 0); /* tracked always: Cmd-. at once */
		return;
	}
	if (!active || !evt->value) {
		return;
	}
	switch (evt->code) {
	case INPUT_KEY_RIGHT: case INPUT_KEY_D: dir = SNAKE_RIGHT; break;
	case INPUT_KEY_DOWN: case INPUT_KEY_S: dir = SNAKE_DOWN; break;
	case INPUT_KEY_LEFT: case INPUT_KEY_A: dir = SNAKE_LEFT; break;
	case INPUT_KEY_UP: case INPUT_KEY_W: dir = SNAKE_UP; break;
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
		if (atomic_get(&cmd_held)) {
			atomic_or(&edges, E_QUIT);
		}
		break;
	default:
		break;
	}
	if (dir >= 0) {
		(void)k_msgq_put(&turn_q, &dir, K_NO_WAIT);
	}
}

INPUT_CALLBACK_DEFINE(NULL, key_cb, NULL);

static bool demo;

/* ------------------------------------------------------------ cells --- */

static uint16_t drawn_food = SNAKE_NONE, drawn_bonus = SNAKE_NONE;

static bool bonus_visible(const struct snake *g)
{
	/* blinks during its last steps: 2 steps on, 2 off */
	return g->bonus != SNAKE_NONE &&
	       (g->bonus_left > SNAKE_BONUS_BLINK || (g->bonus_left & 2) != 0);
}

/* What belongs in cell c according to the game state (enum sd_kind). */
static int cell_kind(const struct snake *g, uint16_t c)
{
	if (c == snake_head(g)) {
		return (g->state == SNAKE_OVER ? SD_DEAD : SD_HEAD) + g->dir;
	}
	if (snake_occupied(g, c)) {
		return SD_BODY;
	}
	if (c == g->food) {
		return SD_FOOD;
	}
	if (c == g->bonus && bonus_visible(g)) {
		return SD_BONUS;
	}
	return SD_EMPTY;
}

static void draw_cell(const struct snake *g, uint16_t c)
{
	int x, y;

	snake_xy(g, c, &x, &y);
	sd_cell(x, y, cell_kind(g, c));
}

/* Redraw whole rows of cells from the game state (after text was cleared). */
static void repair_rows(const struct snake *g, int r0, int r1)
{
	r0 = MAX(r0, 0);
	r1 = MIN(r1, g->h - 1);
	for (int y = r0; y <= r1; y++) {
		for (int x = 0; x < g->w; x++) {
			sd_cell(x, y, cell_kind(g, (uint16_t)(y * g->w + x)));
		}
	}
}

static void draw_foods(const struct snake *g)
{
	uint16_t bonus = bonus_visible(g) ? g->bonus : SNAKE_NONE;

	if (drawn_food != g->food) {
		if (drawn_food != SNAKE_NONE) {
			draw_cell(g, drawn_food); /* eaten: head; else empty */
		}
		if (g->food != SNAKE_NONE) {
			draw_cell(g, g->food);
		}
		drawn_food = g->food;
	}
	if (drawn_bonus != bonus) {
		if (drawn_bonus != SNAKE_NONE) {
			draw_cell(g, drawn_bonus);
		}
		if (bonus != SNAKE_NONE) {
			draw_cell(g, bonus);
		}
		drawn_bonus = bonus;
	}
}

static void draw_all(const struct snake *g)
{
	sd_clear_cells();
	for (int i = 0; i < g->len; i++) {
		draw_cell(g, snake_cell(g, i));
	}
	drawn_food = drawn_bonus = SNAKE_NONE;
	draw_foods(g);
}

/* After one step: tail, neck, head (or the crashed head), food, star. */
static void draw_step(const struct snake *g, uint8_t ev)
{
	if (g->freed != SNAKE_NONE) {
		draw_cell(g, g->freed);
	}
	if (g->prev_head != SNAKE_NONE) {
		int x, y;

		snake_xy(g, g->prev_head, &x, &y);
		sd_cell(x, y, SD_BODY);
	}
	if (ev & (SNAKE_EV_STEP | SNAKE_EV_DIE)) {
		draw_cell(g, snake_head(g));
	}
	draw_foods(g);
}

/* ------------------------------------------------------------ texts --- */

/* mactext rows inside the field for messages (y = 1 + 10 * row) */
#define MSG_ROW1 9
#define MSG_ROW2 11
/* grid rows under the message rows */
#define MSG_CELL_R0 ((1 + MSG_ROW1 * MT_CELL_H - SD_Y0) / SD_CELL)
#define MSG_CELL_R1 ((1 + (MSG_ROW2 + 1) * MT_CELL_H - 1 - SD_Y0) / SD_CELL)

enum msg { MSG_NONE, MSG_READY, MSG_PAUSED, MSG_OVER, MSG_WON };

static int msg_col[2], msg_len[2];

static void msg_line(int i, const char *s)
{
	static const char blanks[] = "                                                  ";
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

static void show_msg(enum msg m, const struct snake *g)
{
	char buf[64];
	const char *l1 = "", *l2 = "";

	switch (m) {
	case MSG_READY:
		l1 = g->flags & SNAKE_F_WRAP ? " zsnake - wrap mode: the walls are open "
					     : " zsnake - eat the kites, avoid walls and your tail ";
		l2 = " Space or an arrow key starts ";
		break;
	case MSG_PAUSED:
		l1 = " Paused ";
		l2 = " Space or P resumes, Q quits ";
		break;
	case MSG_OVER:
	case MSG_WON:
		snprintf(buf, sizeof(buf), " %s score %u, length %u, best %u ",
			 m == MSG_WON ? "You filled the board!" : "Game over -", g->score, g->len,
			 g->high);
		l1 = buf;
		l2 = " Space to play again, Q to quit ";
		break;
	default:
		break;
	}
	msg_line(0, l1);
	msg_line(1, l2);
	if (m == MSG_NONE) {
		/* the text covered cells: draw them again from the game state */
		repair_rows(g, MSG_CELL_R0, MSG_CELL_R1);
	}
}

static enum msg msg_for(const struct snake *g)
{
	switch (g->state) {
	case SNAKE_READY: return MSG_READY;
	case SNAKE_PAUSED: return MSG_PAUSED;
	case SNAKE_OVER: return MSG_OVER;
	case SNAKE_WON: return MSG_WON;
	default: return MSG_NONE;
	}
}

/* status line: labels once, numbers when they change */
#define ST_SCORE_COL 15
#define ST_LEN_COL   31
#define ST_SPEED_COL 45
#define ST_HIGH_COL  57

static void draw_labels(void)
{
	mt_put_str(0, 1, "zsnake", MT_ATTR_INVERSE);
	mt_put_str(0, ST_SCORE_COL - 6, "Score", MT_ATTR_NORMAL);
	mt_put_str(0, ST_LEN_COL - 7, "Length", MT_ATTR_NORMAL);
	mt_put_str(0, ST_SPEED_COL - 6, "Speed", MT_ATTR_NORMAL);
	mt_put_str(0, ST_HIGH_COL - 5, "Best", MT_ATTR_NORMAL);
	if (zsnake_game.flags & SNAKE_F_WRAP) {
		mt_put_str(0, 70, "wrap", MT_ATTR_NORMAL);
	}
	if (demo) {
		mt_put_str(0, 76, "demo", MT_ATTR_INVERSE);
	}
	mt_put_str(1, 1, "Arrows/WASD steer   Space start/pause   P pause   Q/Esc quit",
		   MT_ATTR_NORMAL);
}

struct status {
	uint32_t score, high;
	uint16_t len;
	int speed;
};

static void draw_number(int col, int width, uint32_t v)
{
	char buf[12];

	snprintf(buf, sizeof(buf), "%-*u", width, v);
	mt_put_str(0, col, buf, MT_ATTR_NORMAL);
}

static void update_status(const struct snake *g, struct status *st, bool force)
{
	int speed = SNAKE_PERIOD_START - snake_period(g->eaten) + 1;

	if (force || st->score != g->score) {
		draw_number(ST_SCORE_COL, 6, g->score);
		st->score = g->score;
	}
	if (force || st->len != g->len) {
		draw_number(ST_LEN_COL, 5, g->len);
		st->len = g->len;
	}
	if (force || st->speed != speed) {
		draw_number(ST_SPEED_COL, 2, (uint32_t)speed);
		st->speed = speed;
	}
	if (force || st->high != g->high) {
		draw_number(ST_HIGH_COL, 6, g->high);
		st->high = g->high;
	}
}

/* ------------------------------------------------------------- loop --- */

static K_TIMER_DEFINE(tick_timer, NULL, NULL);
static uint32_t session_high;

static void snake_loop(uint8_t flags, uint32_t seed)
{
	struct snake *g = &zsnake_game;
	struct status st = {0};
	enum msg drawn_msg = MSG_NONE;
	bool msg_valid = false;
	uint64_t t_first = 0, t_last = 0;
	uint32_t idle = 0;
	int8_t d;

	snake_init(g, SNAKE_MAX_W, SNAKE_MAX_H, flags, seed ? NULL : sys_rand32_get, seed);
	g->high = session_high;
	zsnake_stats = (struct zsnake_stats){0};
	zsnake_stats.games = 1;
	sd_init();
	sd_field((flags & SNAKE_F_WRAP) != 0);
	msg_len[0] = msg_len[1] = 0;
	draw_labels();
	update_status(g, &st, true);
	draw_all(g);
	atomic_clear(&edges);
	k_msgq_purge(&turn_q);

	k_timer_start(&tick_timer, K_USEC(1000000 / SNAKE_TICK_HZ),
		      K_USEC(1000000 / SNAKE_TICK_HZ));
	for (;;) {
		uint32_t periods = k_timer_status_sync(&tick_timer);
		uint64_t now = k_cycle_get_64();
		uint32_t c0 = (uint32_t)now, cyc;
		atomic_val_t e = atomic_clear(&edges);
		uint8_t before = g->state;
		bool stepped = false;
		enum msg m;

		if (e & E_QUIT) {
			break;
		}
		while (k_msgq_get(&turn_q, &d, K_NO_WAIT) == 0) {
			(void)snake_turn(g, (uint8_t)d);
		}
		if (e & E_PAUSE) {
			snake_toggle_pause(g);
		}
		if (g->state == SNAKE_READY || g->state == SNAKE_OVER || g->state == SNAKE_WON) {
			idle++;
		} else {
			idle = 0;
		}
		if (demo && idle >= (g->state == SNAKE_READY ? 1u : 3u) * SNAKE_TICK_HZ) {
			e |= E_SPACE;
		}
		if (e & E_SPACE) {
			before = g->state;
			snake_space(g);
			idle = 0;
			if (before == SNAKE_OVER || before == SNAKE_WON) {
				zsnake_stats.games++;
				draw_all(g);
			}
		}
		if (periods > 1) {
			zsnake_stats.late += periods - 1;
		}
		if (zsnake_stats.wakes == 0) {
			t_first = now;
		} else {
			zsnake_stats.ticks += periods;
		}
		t_last = now;
		/* catch up after a late wake-up (at most 8 ticks), draw every step */
		periods = CLAMP(periods, 1, 8);
		for (uint32_t i = 0; i < periods; i++) {
			uint32_t t0 = k_cycle_get_32(), t1;
			uint8_t ev = snake_tick(g);

			if (ev) {
				t1 = k_cycle_get_32();
				zsnake_stats.logic_cyc += t1 - t0;
				draw_step(g, ev);
				zsnake_stats.draw_cyc += k_cycle_get_32() - t1;
				zsnake_stats.steps++;
				stepped = true;
			}
		}
		draw_foods(g); /* bonus blinking */
		m = msg_for(g);
		if (!msg_valid || m != drawn_msg) {
			update_status(g, &st, false);
			show_msg(m, g);
			drawn_msg = m;
			msg_valid = true;
		}
		if (stepped) {
			update_status(g, &st, false);
		}

		zsnake_stats.wakes++;
		cyc = k_cycle_get_32() - c0;
		zsnake_stats.busy_cyc += cyc;
		if (stepped) {
			zsnake_stats.step_cyc += cyc;
			zsnake_stats.max_cyc = MAX(zsnake_stats.max_cyc, cyc);
		}
	}
	k_timer_stop(&tick_timer);
	session_high = g->high;
	zsnake_stats.ms = (uint32_t)k_cyc_to_ms_floor64(t_last - t_first);
}

/* steps per second x 10 */
static uint32_t stats_sps10(void)
{
	const struct zsnake_stats *s = &zsnake_stats;

	return s->ms ? (uint32_t)((uint64_t)s->steps * 10000u / s->ms) : 0;
}

/* full figures for the serial console (parsed by tests/e2e/snow_snake.py) */
static void stats_line(char *buf, size_t len)
{
	const struct zsnake_stats *s = &zsnake_stats;
	uint32_t sps10 = stats_sps10();
	uint32_t avg = s->steps ? (uint32_t)k_cyc_to_us_floor64(s->step_cyc / s->steps) : 0;
	uint32_t max = (uint32_t)k_cyc_to_us_floor64(s->max_cyc);
	uint32_t busy = s->ms ? (uint32_t)(k_cyc_to_us_floor64(s->busy_cyc) / 10u / s->ms) : 0;
	uint32_t logic = s->steps ? (uint32_t)k_cyc_to_us_floor64(s->logic_cyc / s->steps) : 0;
	uint32_t draw = s->steps ? (uint32_t)k_cyc_to_us_floor64(s->draw_cyc / s->steps) : 0;

	snprintf(buf, len,
		 "zsnake: %u steps in %u ms = %u.%u steps/s, %u ticks, %u late, %u us/step avg "
		 "(logic %u, cells %u), %u max, %u%% busy, score %u length %u best %u games %u",
		 s->steps, s->ms, sps10 / 10, sps10 % 10, s->ticks, s->late, avg, logic, draw, max,
		 busy,
		 zsnake_game.score, zsnake_game.len, zsnake_game.high, s->games);
}

static int cmd_zsnake(const struct shell *sh, size_t argc, char **argv)
{
	char buf[192];
	uint8_t flags = 0;
	uint32_t seed = 0, sps10, avg;

	demo = false;
	for (size_t i = 1; i < argc; i++) {
		if (strcmp(argv[i], "demo") == 0) {
			demo = true;
			flags |= SNAKE_F_AUTO;
		} else if (strcmp(argv[i], "wrap") == 0) {
			flags |= SNAKE_F_WRAP;
		} else if (strcmp(argv[i], "seed") == 0 && i + 1 < argc) {
			seed = (uint32_t)strtoul(argv[++i], NULL, 0);
		} else {
			shell_error(sh, "usage: zsnake [demo] [wrap] [seed N]");
			return -EINVAL;
		}
	}
	if (sh != shell_backend_mac_get_ptr()) {
		shell_error(sh, "zsnake runs on the Mac screen shell only");
		return -ENOTSUP;
	}
	shell_print(sh, demo ? "zsnake demo: the computer steers (arrow keys take over), Q quits"
			     : "zsnake: arrows/WASD steer, Space starts/pauses, Q quits");
	k_msleep(100);
	shell_mac_suspend(true);
	mt_console_attach(false); /* no printk on the playing field */
	atomic_clear(&edges);
	active = true;
	snake_loop(flags, seed);
	active = false;
	stats_line(buf, sizeof(buf));
	printk("%s\n", buf); /* serial console only (screen detached) */
	shell_mac_suspend(false);
	sps10 = stats_sps10();
	avg = zsnake_stats.steps
		      ? (uint32_t)k_cyc_to_us_floor64(zsnake_stats.step_cyc / zsnake_stats.steps)
		      : 0;
	shell_print(sh, "zsnake: score %u, length %u, best %u; %u steps, %u.%u steps/s, %u us/step",
		    zsnake_game.score, zsnake_game.len, zsnake_game.high, zsnake_stats.steps,
		    sps10 / 10, sps10 % 10, avg);
	return 0;
}

SHELL_CMD_ARG_REGISTER(zsnake, NULL,
		       "Snake with kites to eat: zsnake [demo] [wrap] [seed N]\n"
		       "Arrows/WASD steer, Space start/pause, P pause, Q/Esc/Cmd-Q quit.\n"
		       "demo: the computer steers. wrap: open walls. seed: repeatable food.",
		       cmd_zsnake, 1, 4);
