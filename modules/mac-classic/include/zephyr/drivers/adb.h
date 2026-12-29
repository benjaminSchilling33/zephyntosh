/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Apple Desktop Bus (ADB) host bus API.
 *
 * Small, controller-independent API: one transaction (SendReset, Flush,
 * Listen, Talk) at a time, plus host-side polling ("autopoll") of device
 * register 0 with service request (SRQ) handling. Data that devices
 * return to polls is delivered to per-address handlers registered by
 * device drivers (keyboard, mouse).
 *
 * Command byte (Inside Macintosh V, ch. 20; mac_rom se/os/adb_mgr.s:234-256,
 * 534-538): addr[7:4] cmd[3:2] reg[1:0], cmd 0 = SendReset (0x00) or Flush
 * (low bits 01), 2 = Listen, 3 = Talk.
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_ADB_H_
#define ZEPHYR_INCLUDE_DRIVERS_ADB_H_

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Maximum number of data bytes in one ADB register transfer */
#define ADB_MAX_DATA 8
/** Number of ADB addresses */
#define ADB_NUM_ADDR 16

#define ADB_CMD_SENDRESET 0x00
#define ADB_CMD_FLUSH(addr)       ((uint8_t)(((addr) << 4) | 0x01))
#define ADB_CMD_LISTEN(addr, reg) ((uint8_t)(((addr) << 4) | 0x08 | ((reg) & 3)))
#define ADB_CMD_TALK(addr, reg)   ((uint8_t)(((addr) << 4) | 0x0C | ((reg) & 3)))

#define ADB_CMD_ADDR(cmd) ((uint8_t)((cmd) >> 4))
#define ADB_CMD_REG(cmd)  ((uint8_t)((cmd) & 3))
#define ADB_CMD_IS_TALK(cmd)   (((cmd) & 0x0C) == 0x0C)
#define ADB_CMD_IS_LISTEN(cmd) (((cmd) & 0x0C) == 0x08)
#define ADB_CMD_IS_RESET(cmd)  (((cmd) & 0x0F) == 0x00)
#define ADB_CMD_IS_FLUSH(cmd)  (((cmd) & 0x0F) == 0x01)

/** Default ADB addresses (Inside Macintosh V, ch. 20) */
#define ADB_ADDR_KEYBOARD 2
#define ADB_ADDR_MOUSE    3

/**
 * @brief Handler for poll data of one ADB address.
 *
 * Called from the system work queue (never from an ISR) with the reply of a
 * Talk Register 0 that the host issued by itself (autopoll report, SRQ
 * scan or periodic poll). @p len is 2..8. Explicit adb_talk() replies go
 * to the caller only.
 */
typedef void (*adb_poll_handler_t)(const struct device *bus, uint8_t addr,
				   const uint8_t *data, size_t len, void *user_data);

/** @brief Information about one device found during enumeration */
struct adb_device_info {
	uint8_t addr;       /**< current address */
	uint8_t handler_id; /**< device handler ID (low byte of register 3) */
	bool present;
};

/** @cond INTERNAL_HIDDEN */
struct adb_driver_api {
	int (*transfer)(const struct device *dev, uint8_t cmd, const uint8_t *tx, size_t tx_len,
			uint8_t *rx, size_t *rx_len, k_timeout_t timeout);
	int (*register_poll_handler)(const struct device *dev, uint8_t addr,
				     adb_poll_handler_t handler, void *user_data);
	int (*set_autopoll)(const struct device *dev, uint16_t addr_mask);
	int (*get_device_info)(const struct device *dev, uint8_t addr,
			       struct adb_device_info *info);
	int (*enumerate)(const struct device *dev, k_timeout_t timeout);
};
/** @endcond */

/**
 * @brief Run one raw ADB transaction and wait for it.
 *
 * @param dev ADB host device.
 * @param cmd Command byte.
 * @param tx Listen data (Listen only), 2..8 bytes.
 * @param tx_len Length of @p tx.
 * @param rx Talk reply buffer (Talk only, may be NULL otherwise).
 * @param rx_len In: size of @p rx. Out: number of reply bytes (0 if the
 *        device did not answer).
 * @param timeout How long to wait (includes queueing behind polls).
 * @retval 0 Done (for Talk: device answered, *rx_len >= 2).
 * @retval -ENODEV Talk: no device answered (bus timeout).
 * @retval -ETIMEDOUT The transceiver did not respond / @p timeout expired.
 * @retval -EBUSY Another caller's transaction is pending.
 * @retval -EINVAL Bad arguments.
 */
static inline int adb_transfer(const struct device *dev, uint8_t cmd, const uint8_t *tx,
			       size_t tx_len, uint8_t *rx, size_t *rx_len, k_timeout_t timeout)
{
	const struct adb_driver_api *api = (const struct adb_driver_api *)dev->api;

	return api->transfer(dev, cmd, tx, tx_len, rx, rx_len, timeout);
}

/** @brief Talk: read register @p reg of the device at @p addr. */
static inline int adb_talk(const struct device *dev, uint8_t addr, uint8_t reg, uint8_t *buf,
			   size_t *len)
{
	return adb_transfer(dev, ADB_CMD_TALK(addr, reg), NULL, 0, buf, len, K_MSEC(200));
}

/** @brief Listen: write 2..8 bytes to register @p reg of the device at @p addr. */
static inline int adb_listen(const struct device *dev, uint8_t addr, uint8_t reg,
			     const uint8_t *data, size_t len)
{
	return adb_transfer(dev, ADB_CMD_LISTEN(addr, reg), data, len, NULL, NULL, K_MSEC(200));
}

/** @brief Flush: clear pending data (e.g. queued keys) of the device at @p addr. */
static inline int adb_flush(const struct device *dev, uint8_t addr)
{
	return adb_transfer(dev, ADB_CMD_FLUSH(addr), NULL, 0, NULL, NULL, K_MSEC(200));
}

/**
 * @brief SendReset: reset all devices to their default address/handler.
 *
 * Does not re-enumerate; call adb_enumerate() for that.
 */
static inline int adb_reset(const struct device *dev)
{
	return adb_transfer(dev, ADB_CMD_SENDRESET, NULL, 0, NULL, NULL, K_MSEC(200));
}

/**
 * @brief Register a handler for poll data of @p addr.
 *
 * Also adds @p addr to the autopoll set. One handler per address.
 */
static inline int adb_register_poll_handler(const struct device *dev, uint8_t addr,
					    adb_poll_handler_t handler, void *user_data)
{
	const struct adb_driver_api *api = (const struct adb_driver_api *)dev->api;

	return api->register_poll_handler(dev, addr, handler, user_data);
}

/**
 * @brief Set the addresses the host polls (bit n = address n).
 *
 * The lowest address in the mask is the "primary" device (normally the
 * keyboard): the transceiver's autopoll is pointed back to it after each
 * SRQ has been serviced. Present devices outside the mask that assert SRQ
 * are still drained (their data is dropped). 0 stops polling.
 */
static inline int adb_set_autopoll(const struct device *dev, uint16_t addr_mask)
{
	const struct adb_driver_api *api = (const struct adb_driver_api *)dev->api;

	return api->set_autopoll(dev, addr_mask);
}

/** @brief Get enumeration information about @p addr. */
static inline int adb_get_device_info(const struct device *dev, uint8_t addr,
				      struct adb_device_info *info)
{
	const struct adb_driver_api *api = (const struct adb_driver_api *)dev->api;

	return api->get_device_info(dev, addr, info);
}

/**
 * @brief SendReset, then Talk Register 3 at addresses 1..15.
 *
 * Blocks (about 50 ms). Updates the device table. Polling is paused while
 * it runs. Returns the number of devices found or a negative errno.
 */
static inline int adb_enumerate(const struct device *dev, k_timeout_t timeout)
{
	const struct adb_driver_api *api = (const struct adb_driver_api *)dev->api;

	return api->enumerate(dev, timeout);
}

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_ADB_H_ */
