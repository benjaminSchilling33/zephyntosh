/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Driver-specific extras of the "apple,mac-adb" host (statistics).
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_MAC_VIA_H_
#define ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_MAC_VIA_H_

#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

struct adb_mac_via_stats {
	uint32_t interrupts;   /**< SR interrupts handled */
	uint32_t transactions; /**< commands started (user + poll) */
	uint32_t reports;      /**< autopoll Reports (incl. after a refusal) */
	uint32_t refused;      /**< commands refused because of a pending Report */
	uint32_t no_reply;     /**< Talks without reply (device timeout) */
	uint32_t srqs;         /**< replies flagged with SRQ */
	uint32_t aborts;       /**< transactions aborted by the step timeout */
	uint32_t spurious;     /**< SR interrupts in idle without /INT (keepalive) */
	uint32_t overruns;     /**< poll data dropped (dispatch ring full) */
};

/** @brief Copy the statistics of an "apple,mac-adb" host. */
int adb_mac_via_get_stats(const struct device *dev, struct adb_mac_via_stats *stats);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_MAC_VIA_H_ */
