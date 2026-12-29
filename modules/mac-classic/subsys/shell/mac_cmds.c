/*
 * Shell commands for the compact Mac: mac info, macos, reboot.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/version.h>

#include <mac/bootinfo.h>
#include <mac/mactext.h>
#ifdef CONFIG_SCSI
#include <mac/scsi.h>
#endif

#define MAC_ROM_BASE 0x400000UL

static const char *const scsi_types[] = {"disk", "tape", "printer", "processor",
					 "worm", "cd-rom", "scanner", "optical"};

static int cmd_mac_info(const struct shell *sh, size_t argc, char **argv)
{
	const struct zboot_info *bi = mac_bootinfo();
	const volatile uint8_t *rom = (const volatile uint8_t *)MAC_ROM_BASE;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "Board     %s, Zephyr %s, CPU 68000 @ 7.8336 MHz", CONFIG_BOARD,
		    KERNEL_VERSION_STRING);
	shell_print(sh, "ROM       checksum %08x, version %04x (at %06lx)",
		    sys_get_be32((const uint8_t *)rom), sys_get_be16((const uint8_t *)rom + 8),
		    MAC_ROM_BASE);
	if (bi != NULL) {
		shell_print(sh, "RAM       %u KB (MemTop %08x), Zephyr owns 0x000000-0x3effff",
			    bi->memtop / 1024U, bi->memtop);
		shell_print(sh, "Boot      ZBoot v%u from SCSI ID %u, image %u bytes, Mac OS "
			    "drivers on IDs 0x%02x", bi->loader_version, bi->boot_scsi_id,
			    bi->image_len, bi->scsi_drvrs);
		shell_print(sh, "Clock     RTC %u s since 1904 at boot", bi->mac_time);
	} else {
		shell_print(sh, "Boot      no ZBoot boot-info block");
	}
	shell_print(sh, "Screen    512x342 1-bit at 0x3fa700, text %dx%d (6x10 font)", MT_COLS,
		    MT_ROWS);
	shell_print(sh, "Uptime    %lld s", k_uptime_get() / 1000);
#ifdef CONFIG_SCSI
	const struct device *host = DEVICE_DT_GET_OR_NULL(DT_NODELABEL(scsi));

	if (host != NULL && device_is_ready(host)) {
		for (uint8_t id = 0; id < 7; id++) {
			struct scsi_inquiry_data inq;

			if (scsi_inquiry(host, id, &inq) == 0) {
				uint8_t t = inq.peripheral & 0x1f;

				shell_print(sh, "SCSI %u    %-8s %-16s %-4s (%s)", id, inq.vendor,
					    inq.product, inq.revision,
					    t < ARRAY_SIZE(scsi_types) ? scsi_types[t] : "other");
			}
		}
	}
#endif
	return 0;
}

static void reboot_now(void)
{
	/* Let the shell finish printing. */
	k_msleep(200);
	sys_reboot(SYS_REBOOT_COLD);
}

static int cmd_reboot(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "Rebooting (ROM -> ZBoot -> Zephyr)...");
	reboot_now();
	return 0;
}

static int cmd_macos(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	/*
	 * One-shot request for ZBoot: the ROM keeps this word on a warm
	 * restart (it is above its boot stack and below the screen buffers);
	 * ZBoot clears it and hands the boot back to the ROM, which starts
	 * Mac OS from the next disk. A power cycle clears it as well.
	 */
	*(volatile uint32_t *)ZBOOT_MACOS_FLAG_ADDR = ZBOOT_MACOS_FLAG_MAGIC;
	shell_print(sh, "Restarting into Mac OS (once)...");
	reboot_now();
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_mac, SHELL_CMD(info, NULL, "RAM, ROM, boot, screen, SCSI",
						  cmd_mac_info),
			       SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(mac, &sub_mac, "Macintosh information", NULL);
SHELL_CMD_REGISTER(reboot, NULL, "Restart (ROM -> ZBoot -> Zephyr)", cmd_reboot);
SHELL_CMD_REGISTER(macos, NULL, "Restart into Mac OS once (ZBoot skips Zephyr)", cmd_macos);
