/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Test controls of the emulated VIA + ADB transceiver ("zephyr,adb-via-emul").
 *
 * The emulator backs the fake <mac/via.h> (emul/include), so the real
 * "apple,mac-adb" host driver runs unmodified on top of it.
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_VIA_EMUL_H_
#define ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_VIA_EMUL_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADB_VIA_EMUL_LOG_SIZE 64

struct adb_via_emul_stats {
	uint32_t commands;      /**< command bytes taken by the transceiver */
	uint32_t resets;        /**< SendReset run on the bus */
	uint32_t flushes;
	uint32_t listens;       /**< Listen run on the bus (with >= 2 bytes) */
	uint32_t talks;         /**< Talk run on the bus (explicit + autopoll) */
	uint32_t autopolls;     /**< autopoll Talks */
	uint32_t reports;       /**< Reports sent to the VIA */
	uint32_t refused;       /**< commands refused because of a Report */
	uint32_t keepalives;    /**< bytes re-sent after 500 ms */
	/**
	 * Transceiver drove a byte (Report) while the VIA was in shift-out
	 * mode because the CPU had just started a command: the Report/command
	 * race. The host sees it as a refused command and reads the Report.
	 */
	uint32_t dir_conflicts;
	uint32_t lost_shifts;   /**< shift while the VIA SR was disabled */
	uint32_t protocol_errors;
	uint32_t kbd_replies;    /**< keyboard Talk R0 replies with data */
	uint32_t kbd_two_key_replies; /**< ... of them carrying two key transitions */
	uint32_t mouse_replies; /**< mouse Talk R0 replies with data */
	/** Last command bytes taken (ring, oldest overwritten) */
	uint8_t log[ADB_VIA_EMUL_LOG_SIZE];
	uint32_t log_count;     /**< total logged (index = count % size) */
};

/** Queue a raw ADB key transition on the emulated keyboard. */
int adb_via_emul_key(const struct device *emul, uint8_t adb_keycode, bool pressed);

/** Queue a mouse movement / button state on the emulated mouse. */
int adb_via_emul_mouse(const struct device *emul, int dx, int dy, bool button);

/** Connect/disconnect the device with default address @p def_addr (2 or 3). */
int adb_via_emul_set_present(const struct device *emul, uint8_t def_addr, bool present);

/** Freeze the transceiver (never clocks / answers) to test host timeouts. */
void adb_via_emul_set_stuck(const struct device *emul, bool stuck);

/** Current address of the device with default address @p def_addr. */
int adb_via_emul_get_addr(const struct device *emul, uint8_t def_addr);

/** Number of key events still queued in the emulated keyboard. */
int adb_via_emul_kbd_pending(const struct device *emul);

/** Last register 2 data Listen'ed to the keyboard (LEDs), or -1. */
int adb_via_emul_kbd_reg2(const struct device *emul);

void adb_via_emul_get_stats(const struct device *emul, struct adb_via_emul_stats *stats);
void adb_via_emul_reset_stats(const struct device *emul);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_ADB_ADB_VIA_EMUL_H_ */
