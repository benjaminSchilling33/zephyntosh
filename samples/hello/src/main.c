/*
 * Hello for the compact Macintosh: banner, board and boot information,
 * a few mactext features, and an uptime line updated by the VIA timer.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/version.h>
#include <zephyr/sys/reboot.h>

#include <mac/bootinfo.h>
#include <mac/mactext.h>

/* Test marker: the boot test looks for this string in mactext_chars. */
#define HELLO_MARKER "MAC-HELLO-OK"

int main(void)
{
	const struct zboot_info *bi = mac_bootinfo();

	printk("Hello from Zephyr %s on the %s!\n", KERNEL_VERSION_STRING, CONFIG_BOARD);
	printk("CPU: Motorola 68000, VIA tick %d Hz, cycle clock %d Hz\n",
	       CONFIG_SYS_CLOCK_TICKS_PER_SEC, CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC);
	printk("Screen: 512x342 1-bit, text %dx%d (6x10 font)\n", MT_COLS, MT_ROWS);
	if (bi != NULL) {
		printk("Boot: ZBoot v%u from SCSI ID %u, ROM version %04x, MemTop %08x\n",
		       bi->loader_version, bi->boot_scsi_id, bi->rom_version,
		       (unsigned int)bi->memtop);
		printk("      image %u bytes, staged at %08x, ROM SP was %08x\n",
		       (unsigned int)bi->image_len, (unsigned int)bi->load_addr,
		       (unsigned int)bi->rom_sp);
	} else {
		printk("Boot: no ZBoot boot-info block found\n");
	}
	printf("stdout works too (picolibc printf).\n");

	mt_put_str(MT_ROWS - 1, 0,
		   " mactext: inverse video status line test                        ",
		   MT_ATTR_INVERSE);
	printk("%s\n", HELLO_MARKER);

	for (;;) {
		char buf[MT_COLS + 1];
		int64_t ms = k_uptime_get();

		if (IS_ENABLED(CONFIG_APP_FAULT_DEMO) && ms > 3000) {
			uintptr_t odd = 0x1001;

			printk("Fault demo: word read from odd address %p\n", (void *)odd);
			/*
			 * In asm: with -mstrict-align GCC would split a C access
			 * through a known-odd pointer into byte reads.
			 */
			__asm__ volatile("move.w (%0), %%d0" :: "a"(odd) : "d0", "memory");
		}
		if (IS_ENABLED(CONFIG_APP_REBOOT_DEMO) && ms > 5000) {
			printk("Reboot demo: sys_reboot()\n");
			sys_reboot(SYS_REBOOT_COLD);
		}

		snprintf(buf, sizeof(buf), " uptime %lld.%03lld s, cycles %u ",
			 ms / 1000, ms % 1000, k_cycle_get_32());
		mt_put_str(MT_ROWS - 1, MT_COLS - 34, buf, MT_ATTR_INVERSE);
		k_sleep(K_MSEC(500));
	}
	return 0;
}
