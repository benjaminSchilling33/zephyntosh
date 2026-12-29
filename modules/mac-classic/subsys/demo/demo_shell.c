/*
 * zdemo runtime: shell command `zdemo`, keyboard state from the Zephyr
 * input subsystem, the timeline loop and the screen hand-over (the same
 * mechanism as `opencode` and the games: shell_mac_suspend(true) ...
 * shell_mac_suspend(false)).
 *
 * The timeline runs on the hardware cycle counter: every frame renders the
 * part at the current demo time, so a slow frame never slows the demo
 * down. Frames are capped at CONFIG_MAC_DEMO_MAX_FPS. Space skips to the
 * next part, Q, Esc or Cmd-Q return to the shell.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/atomic.h>

#include <mac/demo.h>
#include <mac/mactext.h>
#include <mac/shell_mac.h>

#include "demo_draw.h"

#define K_CMD_L BIT(0)
#define K_CMD_R BIT(1)

#define E_SKIP BIT(0)
#define E_QUIT BIT(1)

static atomic_t held;
static atomic_t edges;
static volatile bool active;

/* Exported for tests in the emulator (read from memory by symbol). */
struct zdemo_state {
	uint32_t magic;      /* ZDEMO_MAGIC once initialised */
	uint32_t running;    /* 1 while the demo owns the screen */
	uint32_t part;       /* part on the screen (DEMO_PARTS: over) */
	uint32_t t_ms;       /* demo time of the last frame */
	uint32_t frames;     /* frames drawn in this run */
	uint32_t loops;      /* completed loops (zdemo loop) */
	uint32_t precalc_ms; /* tables, textures, strips (first run only) */
	uint32_t skips;      /* parts skipped with Space */
	uint32_t part_frames[DEMO_PARTS];
	uint32_t part_ms[DEMO_PARTS];     /* time on the screen */
	uint32_t part_busy_us[DEMO_PARTS]; /* drawing time, sum */
	uint32_t part_max_us[DEMO_PARTS];  /* slowest frame */
} zdemo_state;

#define ZDEMO_MAGIC 0x40C3DE30u

static void key_cb(struct input_event *evt, void *user_data)
{
	atomic_val_t bit = 0;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY) {
		return;
	}
	if (evt->code == INPUT_KEY_LEFTMETA) {
		bit = K_CMD_L;
	} else if (evt->code == INPUT_KEY_RIGHTMETA) {
		bit = K_CMD_R;
	}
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
		atomic_or(&edges, E_SKIP);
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

static uint32_t now_ms(void)
{
	return (uint32_t)k_cyc_to_ms_floor64(k_cycle_get_64());
}

static K_TIMER_DEFINE(frame_timer, NULL, NULL);

static void precalc(void)
{
	uint32_t t0 = now_ms();
	uint32_t *s = dd_screen();

	int prog, shown = 0;

	mt_cursor_show(false);
	dd_init();
	dd_fill(s, 0, DEMO_H, 0xFFFFFFFFu);
	if (fx_precalc_step() < 256) {
		dd_text(s, 196, 150, "precalc...", -1, 2, 2, true);
		dd_rect(s, 127, 179, 258, 10, 16);
		dd_rect(s, 128, 180, 256, 8, 0);
		while ((prog = fx_precalc_step()) < 256) {
			if (prog > shown) {
				dd_rect(s, 128 + shown, 180, prog - shown, 8, 16);
				shown = prog;
			}
		}
	}
	if (zdemo_state.precalc_ms == 0) {
		zdemo_state.precalc_ms = MAX(now_ms() - t0, 1u);
	}
	dd_fill(s, 0, DEMO_H, 0xFFFFFFFFu);
}

static void demo_loop(bool loop, int first)
{
	struct zdemo_state *st = &zdemo_state;
	int part = -1;
	uint32_t t0, part_t0 = 0;
	int32_t offset = (int32_t)demo_part_start(first);

	memset(st, 0, offsetof(struct zdemo_state, precalc_ms));
	memset(st->part_frames, 0, sizeof(st->part_frames) * 4);
	st->skips = 0;
	st->magic = ZDEMO_MAGIC;
	precalc();
	st->running = 1;

	t0 = now_ms();
	k_timer_start(&frame_timer, K_USEC(1000000 / CONFIG_MAC_DEMO_MAX_FPS),
		      K_USEC(1000000 / CONFIG_MAC_DEMO_MAX_FPS));
	for (;;) {
		atomic_val_t e = atomic_clear(&edges);
		uint32_t now = now_ms(), t, lt, c0, us;
		int p;

		if (e & E_QUIT) {
			break;
		}
		t = (uint32_t)((int32_t)(now - t0) + offset);
		if ((e & E_SKIP) && part >= 0 && part < DEMO_PARTS) {
			uint32_t next = demo_part_start(part + 1);

			offset += (int32_t)(next - t);
			t = next;
			st->skips++;
		}
		p = demo_part_at(t, &lt);
		if (p >= DEMO_PARTS) {
			if (!loop) {
				break;
			}
			offset -= (int32_t)t;
			t = 0;
			lt = 0;
			p = 0;
			st->loops++;
		}
		if (p != part) {
			if (part >= 0) {
				st->part_ms[part] += now - part_t0;
			}
			part = p;
			part_t0 = now;
			st->part = (uint32_t)p;
			fx_enter(p);
		}
		c0 = k_cycle_get_32();
		fx_frame(p, lt, demo_parts[p].ms);
		us = (uint32_t)k_cyc_to_us_floor32(k_cycle_get_32() - c0);
		st->t_ms = t;
		st->frames++;
		st->part_frames[p]++;
		st->part_busy_us[p] += us;
		st->part_max_us[p] = MAX(st->part_max_us[p], us);
		/* at most MAX_FPS; no wait if the frame was late */
		(void)k_timer_status_sync(&frame_timer);
	}
	k_timer_stop(&frame_timer);
	if (part >= 0 && part < DEMO_PARTS) {
		st->part_ms[part] += now_ms() - part_t0;
	}
	st->part = DEMO_PARTS;
	st->running = 0;
}

/* fps x 10 of part p */
static uint32_t part_fps10(int p)
{
	const struct zdemo_state *st = &zdemo_state;

	return st->part_ms[p] ? st->part_frames[p] * 10000u / st->part_ms[p] : 0;
}

/* share of the part's time spent drawing, in percent (the rest waits for the frame timer) */
static uint32_t part_cpu(int p)
{
	const struct zdemo_state *st = &zdemo_state;

	return st->part_ms[p] ? MIN(st->part_busy_us[p] / (st->part_ms[p] * 10u), 100u) : 0;
}

/* frames per second the drawing alone would allow, x 10 */
static uint32_t part_cap10(int p)
{
	const struct zdemo_state *st = &zdemo_state;
	uint32_t avg = st->part_frames[p] ? st->part_busy_us[p] / st->part_frames[p] : 0;

	return avg ? 10000000u / avg : 0;
}

/*
 * `zdemo bench`: what the machine gives us, in nominal 68000 cycles per
 * microsecond (7.83 = no interrupts, no wait states): a register-only
 * loop, long stores and long copies (the screen and plain RAM).
 */
static uint32_t bench_us(int what, uint32_t n)
{
	uint32_t c0 = k_cycle_get_32();

	for (uint32_t i = 0; i < n; i++) {
		switch (what) {
		case 0: {
#if defined(__m68k__)
			uint32_t k = 9999; /* 10 cycles per dbra */

			__asm__ volatile("1: dbra %0,1b" : "+d"(k));
#endif
			break;
		}
		case 1: dd_fill(dd_screen(), 0, DEMO_H, 0xFFFFFFFFu); break;
		case 2: dd_fill(dd_back, 0, DEMO_H, 0xFFFFFFFFu); break;
		case 3: dd_copy(dd_screen(), dd_back, 0, DEMO_H); break;
		default: break;
		}
	}
	return (uint32_t)k_cyc_to_us_floor32(k_cycle_get_32() - c0);
}

static void bench(const struct shell *sh)
{
	static const char *const names[] = {"dbra loop", "fill screen", "fill RAM", "copy to screen"};
	/* nominal cycles per call: 10000 x 10; 16 x 12 + loop per row */
	static const uint32_t cyc[] = {100000, 342 * (16 * 12 + 18), 342 * (16 * 12 + 18),
				       342 * (16 * 20 + 18)};

	uint32_t res[4];

	dd_init();
	k_msleep(50);
	shell_mac_suspend(true);
	mt_console_attach(false);
	for (int w = 0; w < 4; w++) {
		res[w] = bench_us(w, 20);
	}
	shell_mac_suspend(false);
	for (int w = 0; w < 4; w++) {
		uint32_t us = res[w];
		uint32_t mhz100 = us ? (uint32_t)((uint64_t)cyc[w] * 20 * 100 / us) : 0;

		shell_print(sh, "zdemo bench: %-14s %6u us per call, %u.%02u nominal MHz", names[w],
			    us / 20, mhz100 / 100, mhz100 % 100);
		printk("zdemo bench: %s %u us per call, %u.%02u nominal MHz\n", names[w], us / 20,
		       mhz100 / 100, mhz100 % 100);
	}
}

static int cmd_zdemo(const struct shell *sh, size_t argc, char **argv)
{
	bool loop = false;
	int first = 0;
	uint32_t total_ms = 0, total_frames = 0;

	if (argc == 2 && strcmp(argv[1], "bench") == 0) {
		bench(sh);
		return 0;
	}
	for (size_t i = 1; i < argc; i++) {
		if (strcmp(argv[i], "loop") == 0) {
			loop = true;
		} else if (argv[i][0] >= '1' && argv[i][0] <= '0' + DEMO_PARTS && argv[i][1] == '\0') {
			first = argv[i][0] - '1';
		} else {
			shell_error(sh, "usage: zdemo [loop] [1-%d] | zdemo bench", DEMO_PARTS);
			return -EINVAL;
		}
	}
	if (sh != shell_backend_mac_get_ptr()) {
		shell_error(sh, "zdemo runs on the Mac screen shell only");
		return -ENOTSUP;
	}
	shell_print(sh, "zdemo: 40C3 demo, Space skips a part, Q quits");
	k_msleep(100);
	shell_mac_suspend(true);
	mt_console_attach(false); /* no printk on the demo */
	atomic_clear(&edges);
	active = true;
	demo_loop(loop, first);
	active = false;

	/* full figures for the serial console (parsed by tests/e2e/snow_demo.py) */
	for (int p = 0; p < DEMO_PARTS; p++) {
		const struct zdemo_state *st = &zdemo_state;
		uint32_t f10 = part_fps10(p), c10 = part_cap10(p);

		if (st->part_frames[p] == 0) {
			continue;
		}
		printk("zdemo: part %d %s: %u frames in %u ms = %u.%u fps, draw %u us/frame avg "
		       "(%u.%u fps possible), %u max, cpu %u%%\n",
		       p + 1, demo_parts[p].name, st->part_frames[p], st->part_ms[p], f10 / 10,
		       f10 % 10, st->part_frames[p] ? st->part_busy_us[p] / st->part_frames[p] : 0,
		       c10 / 10, c10 % 10, st->part_max_us[p], part_cpu(p));
		total_ms += st->part_ms[p];
		total_frames += st->part_frames[p];
	}
	printk("zdemo: %u frames in %u ms, precalc %u ms, %u skips, %u loops\n", total_frames,
	       total_ms, zdemo_state.precalc_ms, zdemo_state.skips, zdemo_state.loops);
	shell_mac_suspend(false);
	for (int p = 0; p < DEMO_PARTS; p++) {
		uint32_t f10 = part_fps10(p);

		if (zdemo_state.part_frames[p] == 0) {
			continue;
		}
		shell_print(sh, "zdemo: %d %-8s %4u frames %3u.%u fps, CPU %3u%% drawing", p + 1,
			    demo_parts[p].name, zdemo_state.part_frames[p], f10 / 10, f10 % 10,
			    part_cpu(p));
	}
	shell_print(sh, "zdemo: %u frames in %u.%u s", total_frames, total_ms / 1000,
		    (total_ms / 100) % 10);
	return 0;
}

SHELL_CMD_ARG_REGISTER(zdemo, NULL,
		       "40C3 demo on the Mac screen: zdemo [loop] [first part 1-7]\n"
		       "Space skips to the next part, Q/Esc/Cmd-Q quit.\n"
		       "loop: start over after the credits until a key quits.\n"
		       "zdemo bench: CPU time left for the frame loop (no demo).",
		       cmd_zdemo, 1, 2);
