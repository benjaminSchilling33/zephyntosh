/*
 * Zephyr boot banner on the compact Mac screen: the Zephyr kite logo
 * (1-bit bitmap, zephyr_logo.c) next to a "ZEPHYR" block-letter banner and
 * a version/machine line. It is printed with printk, so the SCC A serial
 * mirror gets the same text (with '#' letters; the logo cannot go there).
 *
 * Runs at APPLICATION level, priority 98: after the "*** Booting Zephyr OS
 * build ... ***" line (printed between POST_KERNEL and APPLICATION) and
 * before shell_mac_start (99), which prints the board summary and the
 * prompt. Nothing clears the screen afterwards; the banner scrolls away with
 * the text (mactext scrolls frame buffer lines, so the logo moves along).
 *
 * The Zephyr name and logo are trademarks of the Linux Foundation; see NOTICE.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/printk.h>
#include <zephyr/version.h>

#include <mac/bootinfo.h>
#include <mac/mactext.h>

#if defined(CONFIG_BOARD_MAC_CLASSIC)
#define MAC_MODEL "Macintosh Classic"
#elif defined(CONFIG_BOARD_MAC_SE)
#define MAC_MODEL "Macintosh SE"
#else
#define MAC_MODEL "compact Macintosh"
#endif

/* CPU clock = C7M = 10 x the VIA clock (783360 Hz) */
#define CPU_HZ (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC * 10U)

/* Block letters; each '#' becomes a solid (inverse space) cell on screen. */
static const char *const art[] = {
	"########  ########  #######   ##    ##  ##    ##  ####### ",
	"     ##   ##        ##    ##  ##    ##   ##  ##   ##    ##",
	"    ##    ##        ##    ##  ##    ##    ####    ##    ##",
	"   ##     ######    #######   ########     ##     ####### ",
	"  ##      ##        ##        ##    ##     ##     ##  ##  ",
	" ##       ##        ##        ##    ##     ##     ##   ## ",
	"########  ########  ##        ##    ##     ##     ##    ##",
};
#define ART_LINES ARRAY_SIZE(art)

#ifdef CONFIG_MAC_BOOT_LOGO
extern const uint16_t zephyr_logo_width, zephyr_logo_height;
extern const uint8_t zephyr_logo_bits[];
/* Logo at pixel x = 8 (byte aligned), covering text columns 1..22. */
#define LOGO_X    8
#define TEXT_COL  24
#else
#define TEXT_COL  0
#endif

/* Lines printed by the banner: art, tagline, machine line, blank. */
#define BANNER_LINES (ART_LINES + 3)

static void indent(void)
{
	printk("%*s", TEXT_COL, "");
}

static int mac_boot_banner(void)
{
	const struct zboot_info *bi = mac_bootinfo();
	uint32_t ram_kb = (bi != NULL) ? bi->memtop / 1024U : 0;
	int row, col;

	for (size_t i = 0; i < ART_LINES; i++) {
		indent();
		printk("%s\n", art[i]);
	}
	indent();
	printk("The Zephyr Project RTOS - zephyrproject.org\n");
	printk("Zephyr RTOS %s on %s - %s, 68000 @ %u.%02u MHz", KERNEL_VERSION_STRING,
	       CONFIG_BOARD, MAC_MODEL, CPU_HZ / 1000000U, (CPU_HZ / 10000U) % 100U);
	if (ram_kb % 1024U == 0 && ram_kb != 0) {
		printk(", %u MB\n\n", ram_kb / 1024U);
	} else if (ram_kb != 0) {
		printk(", %u KB\n\n", ram_kb);
	} else {
		printk("\n\n");
	}

	/* Screen only: solid letters and the logo, on the rows just printed. */
	mt_get_cursor(&row, &col);
	row -= BANNER_LINES;
	for (size_t i = 0; i < ART_LINES; i++) {
		if (row + (int)i < 0) {
			continue; /* already scrolled away */
		}
		for (int c = 0; art[i][c] != '\0' && TEXT_COL + c < MT_COLS; c++) {
			if (art[i][c] == '#') {
				mt_put_cell(row + (int)i, TEXT_COL + c, ' ', MT_ATTR_INVERSE);
			}
		}
	}
#ifdef CONFIG_MAC_BOOT_LOGO
	(void)mt_draw_bitmap(LOGO_X, MT_ORIGIN_Y + row * MT_CELL_H, zephyr_logo_width,
			     zephyr_logo_height, zephyr_logo_bits);
#endif
	return 0;
}

SYS_INIT(mac_boot_banner, APPLICATION, 98);
