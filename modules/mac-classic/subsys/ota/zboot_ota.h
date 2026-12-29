/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZBOOT_OTA_PRIV_H_
#define ZBOOT_OTA_PRIV_H_

#include <stdbool.h>
#include <mac/zboot_ota.h>

struct zboot_ota_info {
	int running_area;         /* 0 = A, 1 = B, -1 unknown */
	bool bcb_valid;
	bool slot1_trailer_unset;
	int swap_type;            /* BOOT_SWAP_TYPE_* of slot1/slot0 */
	struct zboot_bcb bcb;
};

/** Mark the running image confirmed (MCUboot trailer + BCB). */
int zboot_ota_confirm(void);
/** Clear the BCB trial flags after the trailer has been confirmed. */
int zboot_ota_confirmed(void);
int zboot_ota_status(struct zboot_ota_info *info);

#endif
