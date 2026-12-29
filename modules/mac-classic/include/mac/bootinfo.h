/*
 * Boot-info block left by the ZBoot loader at 0x3F0000.
 * Layout is shared with loader/zboot.S (offsets ZBI_*); keep both in sync.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_BOOTINFO_H_
#define MAC_BOOTINFO_H_

#include <stdint.h>

#define ZBOOT_INFO_ADDR    0x3F0000UL
#define ZBOOT_INFO_MAGIC   0x5A424931UL /* 'ZBI1' */
#define ZBOOT_INFO_VERSION 1

struct zboot_info {
	uint32_t magic;          /* 0x00 'ZBI1' */
	uint16_t version;        /* 0x04 */
	uint16_t size;           /* 0x06 sizeof(struct zboot_info) */
	uint32_t memtop;         /* 0x08 MemTop  (0x108) */
	uint32_t scrnbase;       /* 0x0C ScrnBase (0x824) */
	uint32_t rombase;        /* 0x10 ROMBase (0x2AE) */
	uint16_t rom_version;    /* 0x14 *(u16 *)(ROMBase + 8) */
	uint16_t boot_scsi_id;   /* 0x16 SCSI ID the loader ran from (D5) */
	uint32_t mac_time;       /* 0x18 Time (0x20C), seconds since 1904 */
	uint32_t image_len;      /* 0x1C bytes copied to 0 */
	uint32_t image_sum;      /* 0x20 32-bit word sum of the image */
	uint32_t rom_sp;         /* 0x24 SP when the ROM called the loader */
	uint32_t syszone;        /* 0x28 SysZone (0x2A6) */
	uint16_t hwcfgflags;     /* 0x2C HWCfgFlags (0xB22) */
	uint8_t  scsi_drvrs;     /* 0x2E SCSIDrvrs (0xB2E) */
	uint8_t  loader_version; /* 0x2F */
	uint16_t time_dbra;      /* 0x30 TimeDBRA (0xD00): DBRA loops per ms */
	uint16_t time_sccdb;     /* 0x32 TimeSCCDB (0xD02) */
	uint8_t  keymap[16];     /* 0x34 KeyMap (0x174) */
	uint32_t load_addr;      /* 0x44 where the loader staged the image */
	uint32_t checksum;       /* 0x48 sum of the preceding 32-bit words */
} __packed __aligned(4);

#define ZBOOT_INFO_SIZE 0x4C

/*
 * One-shot "boot Mac OS" request (shell command `macos`): Zephyr writes
 * the magic here and reboots; ZBoot sees it, clears it and returns to the
 * ROM without loading Zephyr. Shared with loader/zboot.S (MacosFlag).
 */
#define ZBOOT_MACOS_FLAG_ADDR  0x3F0FF0UL
#define ZBOOT_MACOS_FLAG_MAGIC 0x4D41434FUL /* 'MACO' */

/*
 * Returns the copy of the boot-info block taken early during boot, or NULL
 * if no valid block was found (e.g. image started by other means).
 */
const struct zboot_info *mac_bootinfo(void);

#endif /* MAC_BOOTINFO_H_ */
