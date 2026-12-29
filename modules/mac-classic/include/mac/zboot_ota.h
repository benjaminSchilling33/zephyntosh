/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ZBoot boot control block (BCB) and the MCUmgr OTA glue.
 *
 * Disk layout (loader/mkdisk.py, 512-byte blocks):
 *
 *   0..63        DDM + Apple partition map
 *   64..95       ZBoot loader (Apple_Driver)
 *   96..127      placeholder "HFS" partition; block 127 = boot control block
 *   128..2111    image area A (slot), 992 KiB
 *   2112..4095   image area B (slot), 992 KiB
 *
 * Each image area holds an MCUboot-format image (big-endian header of
 * hdr_size bytes, a multiple of 512, then the raw zephyr.bin, then the
 * TLVs) and, at its end, the MCUboot trailer used by MCUmgr.
 *
 * The BCB tells ZBoot (v2+) which payload to load: primary {block, len,
 * sum} (block = first block after the MCUboot header, sum = ZBoot's 32-bit
 * word sum). Without a valid BCB, ZBoot uses its own header (image area A).
 * Trial boots: with BCB_F_TRIAL set ZBoot sets BCB_F_TRIED and boots the
 * primary. If it finds TRIAL and TRIED already set (the new image was not
 * confirmed before the next reset), it swaps primary and fallback, sets
 * BCB_F_REVERTED and boots the fallback.
 *
 * Shared with loader/zboot.S (BCB_*) and loader/mkdisk.py.
 */

#ifndef MAC_ZBOOT_OTA_H_
#define MAC_ZBOOT_OTA_H_

#include <stdint.h>

#define ZBOOT_BCB_LBA       127U
#define ZBOOT_BCB_MAGIC     0x5A424331UL /* 'ZBC1' */
#define ZBOOT_BCB_VERSION   1U

#define ZBOOT_BCB_F_TRIAL    0x0001U /* primary is on probation */
#define ZBOOT_BCB_F_TRIED    0x0002U /* ZBoot started the trial boot */
#define ZBOOT_BCB_F_REVERTED 0x0004U /* ZBoot fell back; Zephyr cleans up */

/* First loader version that reads (and writes) the BCB. */
#define ZBOOT_BCB_MIN_LOADER 2U

struct zboot_bcb_entry {
	uint32_t block; /* first block of the raw image (after the MCUboot header) */
	uint32_t len;   /* bytes */
	uint32_t sum;   /* 32-bit big-endian word sum over (len + 3) / 4 words */
} __packed;

struct zboot_bcb {
	uint32_t magic;                  /* 0x00 'ZBC1' */
	uint16_t version;                /* 0x04 */
	uint16_t flags;                  /* 0x06 ZBOOT_BCB_F_* */
	struct zboot_bcb_entry primary;  /* 0x08 */
	struct zboot_bcb_entry fallback; /* 0x14 len 0 = none */
	uint32_t seq;                    /* 0x20 incremented by every writer */
	uint8_t reserved[0x1fc - 0x24];
	uint32_t checksum;               /* 0x1FC sum of the 127 words before */
} __packed __aligned(4);

#endif /* MAC_ZBOOT_OTA_H_ */
