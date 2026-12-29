/*
 * Apple compact Macintosh (SE class) SoC support.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/platform/hooks.h>
#include <zephyr/sys/reboot.h>

#include <mac/via.h>
#include <mac/bootinfo.h>

/* ROM base and the reset PC in the ROM header (mac_rom se/boot/vectors.s:45-50). */
#define MAC_ROM_BASE     0x400000UL
#define MAC_ROM_RESET_PC (MAC_ROM_BASE + 4)
/*
 * Low-memory WarmStart signature: with 'WLSC' the ROM skips its destructive
 * RAM test on restart (mac_rom se/boot/boot_install.s:50-57, 105-110), like a
 * Mac OS "Restart". Low memory is Zephyr's at this point, so we may write it.
 */
#define MAC_WARMSTART    0x0CFCUL
#define MAC_WARMSTART_MAGIC 0x574C5343UL /* 'WLSC' */

static __noinit struct zboot_info bootinfo_copy;
static __noinit uint32_t bootinfo_valid; /* == ZBOOT_INFO_MAGIC when valid */

const struct zboot_info *mac_bootinfo(void)
{
	return bootinfo_valid == ZBOOT_INFO_MAGIC ? &bootinfo_copy : NULL;
}

static void bootinfo_capture(void)
{
	const uint32_t *w = (const uint32_t *)ZBOOT_INFO_ADDR;
	const struct zboot_info *bi = (const struct zboot_info *)ZBOOT_INFO_ADDR;
	uint32_t sum = 0;

	bootinfo_valid = 0;
	if (bi->magic != ZBOOT_INFO_MAGIC || bi->size != ZBOOT_INFO_SIZE) {
		return;
	}
	for (size_t i = 0; i < offsetof(struct zboot_info, checksum) / 4; i++) {
		sum += w[i];
	}
	if (sum != bi->checksum) {
		return;
	}
	memcpy(&bootinfo_copy, bi, sizeof(bootinfo_copy));
	bootinfo_valid = ZBOOT_INFO_MAGIC;
}

/* Runs before BSS is cleared (arch/m68k/core/prep_c.c). */
void soc_prep_hook(void)
{
	/* The loader already quiesced the machine; make sure again. */
	mac_via_write(MAC_VIA_IER, 0x7f);
	mac_via_write(MAC_VIA_IFR, 0x7f);
	/* Sound off, 5380 IRQ masked; main screen and main sound buffer. */
	mac_via_write(MAC_VIA_ORB, mac_via_read(MAC_VIA_ORB) |
		      MAC_VIA_PB_SND_OFF | MAC_VIA_PB_SCSI_MASK);
	mac_via_write(MAC_VIA_ORA, (mac_via_read(MAC_VIA_ORA) & ~MAC_VIA_PA_VOL_MASK) |
		      MAC_VIA_PA_PAGE2 | MAC_VIA_PA_SNDPG2);

	if (IS_ENABLED(CONFIG_MAC68K_BOOTINFO)) {
		bootinfo_capture();
	}
}

/*
 * Reboot through the ROM's reset entry. Never execute RESET from RAM: on the
 * SE/Classic it brings back the ROM overlay at 0 (docs/hardware-reference.md
 * "ROM overlay").
 */
void sys_arch_reboot(int type)
{
	ARG_UNUSED(type);

	__asm__ volatile("move.w #0x2700, %%sr" ::: "memory");
	mac_via_write(MAC_VIA_IER, 0x7f);
	mac_via_write(MAC_VIA_ORB, mac_via_read(MAC_VIA_ORB) | MAC_VIA_PB_SND_OFF);
	*(volatile uint32_t *)MAC_WARMSTART = MAC_WARMSTART_MAGIC;
	__asm__ volatile("movea.l (%0), %%a0\n\t"
			 "jmp (%%a0)"
			 :: "a"(MAC_ROM_RESET_PC) : "a0", "memory");
	CODE_UNREACHABLE;
}
