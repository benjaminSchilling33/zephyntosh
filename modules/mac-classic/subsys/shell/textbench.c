/*
 * `textbench`: text console throughput on the Mac screen (mactext).
 *
 * Each test draws about 10 KB of text through one output path and reports
 * characters per second (VIA timer, i.e. emulated time in Snow):
 *   lines   mt_write() of 80-column lines, no scrolling
 *   scroll  mt_write() of 80-column lines at the bottom (one scroll each)
 *   putc    mt_putc() per character (the printk/stdout hook path)
 *   printk  printk() of lines (screen + SCC UART console hook)
 *   shell   shell_print() of lines (shell_mac transport)
 *   cells   mt_put_str() of whole rows (maccon grid backend path)
 *   grid    mt_scroll() of rows 1..29 + a new row (maccon's scrolling)
 * The results are printed at the end (the screen is cleared before).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include <mac/mactext.h>

#define TB_LINE 80
#define TB_ROWS 32

static char tb_line[TB_LINE + 3];

static void tb_fill(int n)
{
	/* 0x21 + (i * 7 + n * 3) % 94, without a division per character */
	unsigned int v = (unsigned int)(n * 3) % 94U;

	for (int i = 0; i < TB_LINE; i++) {
		tb_line[i] = (char)(0x21 + v);
		v += 7U;
		if (v >= 94U) {
			v -= 94U;
		}
	}
	tb_line[TB_LINE] = '\r';
	tb_line[TB_LINE + 1] = '\n';
	tb_line[TB_LINE + 2] = 0;
}

static uint32_t tb_rate(uint32_t chars, uint32_t cyc)
{
	uint64_t hz = sys_clock_hw_cycles_per_sec();

	return cyc ? (uint32_t)((uint64_t)chars * hz / cyc) : 0;
}

/*
 * `textbench pattern`: a fixed screen that exercises every glyph at every
 * pixel phase, inverse video, wrap, tabs, erase, the scroll region and the
 * cell API, for pixel comparisons between console versions. The cursor is
 * hidden while "PATTERN DONE" is on the screen (5 s), then shown again.
 */
static void tb_pattern(void)
{
	char buf[100];

	mt_clear();
	for (int r = 0; r < 8; r++) {
		int n = 0;

		for (int i = 0; i < MT_COLS; i++) {
			buf[n++] = (char)(0x20 + (i + r * 11) % 96);
		}
		mt_write(buf, n); /* exactly 85 columns: wraps at the next char */
	}
	mt_puts("\r\nnormal \033[7m inverse \033[0m normal \033[7mINV\033[27m x\ttab\tt2\t|\r\n");
	mt_puts("abcdefghijklmnopqrstuvwxyz0123456789 erase-from-here>XXXXXXXXXXXXXXXXXXXX");
	mt_puts("\033[20D\033[K<\r\n");
	mt_puts("1234567890\033[5D\033[1K\r\n");
	mt_puts("\033[7m");
	for (int i = 0; i < 100; i++) {
		mt_putc((char)('A' + i % 26));
	}
	mt_puts("\033[0m\r\n");
	for (int r = 0; r < 30; r++) { /* scroll the whole screen */
		snprintf(buf, sizeof(buf), "scroll line %02d: the quick brown fox jumps over "
			 "the lazy dog %d\r\n", r, r * r);
		mt_puts(buf);
	}
	mt_put_str(0, 0, " status row through the cell API ", MT_ATTR_INVERSE);
	mt_put_str(1, 60, "cells at col 60", MT_ATTR_NORMAL);
	mt_set_row_attr(2, MT_ATTR_INVERSE);
	mt_scroll(10, 20, -2);
	mt_scroll(21, 30, 3);
	mt_clear_eol(5, 40);
	mt_put_cell(MT_ROWS - 1, MT_COLS - 1, '#', MT_ATTR_INVERSE);
	mt_goto(MT_ROWS - 2, 0);
	mt_puts("PATTERN DONE");
	mt_cursor_show(false);
	k_msleep(5000);
	mt_puts("\r\n");
	mt_cursor_show(true);
}

static int cmd_textbench(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const names[] = {"lines", "scroll", "putc", "printk", "shell", "cells",
					    "grid"};
	uint32_t res[ARRAY_SIZE(names)], chars[ARRAY_SIZE(names)];
	uint32_t t0;
	int k = 0;

	if (argc > 1 && strcmp(argv[1], "pattern") == 0) {
		tb_pattern();
		return 0;
	}

	/* lines: 4 screens of 32 x 80 without scrolling */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int s = 0; s < 4; s++) {
		mt_clear();
		for (int r = 0; r < TB_ROWS; r++) {
			tb_fill(r + s);
			mt_write(tb_line, TB_LINE + (r < TB_ROWS - 1 ? 2 : 0));
			chars[k] += TB_LINE;
		}
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* scroll: 128 lines written on the last row */
	mt_goto(MT_ROWS - 1, 0);
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int r = 0; r < 128; r++) {
		tb_fill(r);
		mt_write(tb_line, TB_LINE + 2);
		chars[k] += TB_LINE;
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* putc: 4 screens, one call per character */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int s = 0; s < 4; s++) {
		mt_clear();
		for (int r = 0; r < TB_ROWS; r++) {
			tb_fill(r + s);
			for (int i = 0; i < TB_LINE + (r < TB_ROWS - 1 ? 2 : 0); i++) {
				mt_putc(tb_line[i]);
			}
			chars[k] += TB_LINE;
		}
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* printk: 2 screens (also goes to the SCC console) */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int s = 0; s < 2; s++) {
		mt_clear();
		for (int r = 0; r < TB_ROWS; r++) {
			tb_fill(r + s);
			tb_line[TB_LINE] = 0;
			printk("%s%s", tb_line, r < TB_ROWS - 1 ? "\n" : "");
			chars[k] += TB_LINE;
		}
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* shell: 4 screens via the shell transport (the shell adds CR LF) */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int s = 0; s < 4; s++) {
		mt_clear();
		for (int r = 0; r < TB_ROWS - 1; r++) {
			tb_fill(r + s);
			tb_line[TB_LINE] = 0;
			shell_print(sh, "%s", tb_line);
			chars[k] += TB_LINE;
		}
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* cells: 4 screens of whole rows through the cell API */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int s = 0; s < 4; s++) {
		for (int r = 0; r < MT_ROWS; r++) {
			tb_fill(r + s);
			tb_line[TB_LINE] = 0;
			mt_put_str(r, 0, tb_line, (r == 0) ? MT_ATTR_INVERSE : MT_ATTR_NORMAL);
			chars[k] += TB_LINE;
		}
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/* grid: maccon-style output, scroll rows 1..29 by one, new row 29 */
	chars[k] = 0;
	t0 = k_cycle_get_32();
	for (int r = 0; r < 128; r++) {
		tb_fill(r);
		tb_line[TB_LINE] = 0;
		mt_scroll(1, 29, 1);
		mt_put_str(29, 0, tb_line, MT_ATTR_NORMAL);
		chars[k] += TB_LINE;
	}
	mt_flush();
	res[k] = k_cycle_get_32() - t0;
	k++;

	/*
	 * Pure rendering cost with interrupts locked, in pieces well below the
	 * 83 ms VIA T2 wrap: chars/s of 20-char writes at 100% CPU, and the
	 * cost of one newline on the last row (a scroll) in VIA clocks.
	 */
	uint32_t raw_lines = 0, raw_scroll = 0, cpu_free, busy_locked = 0, busy_open;

	mt_clear();
	for (int r = 0; r < TB_ROWS; r++) {
		tb_fill(r);
		for (int i = 0; i < TB_LINE; i += 20) {
			unsigned int key = irq_lock();

			t0 = k_cycle_get_32();
			mt_write(tb_line + i, 20);
			mt_flush();
			raw_lines += k_cycle_get_32() - t0;
			irq_unlock(key);
		}
		mt_write("\r\n", r < TB_ROWS - 1 ? 2 : 0);
	}
	mt_goto(MT_ROWS - 1, 0);
	for (int r = 0; r < 8; r++) {
		unsigned int key = irq_lock();

		t0 = k_cycle_get_32();
		mt_write("\r\n", 2);
		mt_flush();
		raw_scroll += k_cycle_get_32() - t0;
		irq_unlock(key);
		mt_write("x", 1);
	}
	/* Share of the CPU left by interrupts / other threads: same loop. */
	for (int i = 0; i < 10; i++) {
		unsigned int key = irq_lock();

		t0 = k_cycle_get_32();
		for (volatile int j = 0; j < 1000; j++) {
		}
		busy_locked += k_cycle_get_32() - t0;
		irq_unlock(key);
	}
	t0 = k_cycle_get_32();
	for (int i = 0; i < 10; i++) {
		for (volatile int j = 0; j < 1000; j++) {
		}
	}
	busy_open = k_cycle_get_32() - t0;
	cpu_free = busy_open ? (uint32_t)((uint64_t)busy_locked * 100U / busy_open) : 0;

	mt_clear();
	shell_print(sh, "textbench raw    %u chars/s lines, %u us/scroll (irqs off), cpu %u%%",
		    tb_rate(TB_ROWS * TB_LINE, raw_lines),
		    (uint32_t)((uint64_t)raw_scroll * 1000000U / 8U / sys_clock_hw_cycles_per_sec()),
		    cpu_free);
	for (int i = 0; i < k; i++) {
		uint32_t ms = (uint32_t)((uint64_t)res[i] * 1000U / sys_clock_hw_cycles_per_sec());

		shell_print(sh, "textbench %-6s %6u chars %6u ms %7u chars/s", names[i], chars[i],
			    ms, tb_rate(chars[i], res[i]));
	}
	return 0;
}

SHELL_CMD_ARG_REGISTER(textbench, NULL,
		       "Text console throughput test (clears the screen); "
		       "'textbench pattern' draws a fixed test screen",
		       cmd_textbench, 1, 1);
