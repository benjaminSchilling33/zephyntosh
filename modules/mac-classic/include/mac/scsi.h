/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Minimal SCSI host (initiator) transport API.
 *
 * Zephyr has no SCSI subsystem. This header defines a small one that is just
 * big enough for polled single-initiator buses such as the NCR 5380 in the
 * compact Macs: one command at a time, no disconnect/reselect, no
 * messages beyond COMMAND COMPLETE (the initiator never asserts ATN).
 *
 * A transaction is described by @ref scsi_xfer and run with
 * scsi_transfer(). For simple commands the data phase moves bytes to/from
 * @ref scsi_xfer.buf. Targets with self-describing variable-length data
 * (DaynaPORT READ returns 1..N framed packets) install a @ref
 * scsi_xfer.data_phase callback instead and drive the bus with the
 * primitives scsi_wait_phase(), scsi_data_in() and scsi_data_out().
 *
 * All multi-byte fields on the wire are big-endian; helpers in this file use
 * sys_put_be16()/sys_get_be16() so they work on the big-endian 68000 and on
 * little-endian test hosts alike.
 */

#ifndef MAC_SCSI_H_
#define MAC_SCSI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @name SCSI bus phases (MSG, C/D, I/O as bits 2..0) */
/** @{ */
#define SCSI_PHASE_DATA_OUT 0
#define SCSI_PHASE_DATA_IN  1
#define SCSI_PHASE_COMMAND  2
#define SCSI_PHASE_STATUS   3
#define SCSI_PHASE_MSG_OUT  6
#define SCSI_PHASE_MSG_IN   7
/** @} */

/** @name Status bytes */
/** @{ */
#define SCSI_STATUS_GOOD            0x00
#define SCSI_STATUS_CHECK_CONDITION 0x02
#define SCSI_STATUS_BUSY            0x08
#define SCSI_STATUS_INVALID         0xff /**< no STATUS phase was seen */
/** @} */

/** @name Messages */
/** @{ */
#define SCSI_MSG_COMMAND_COMPLETE 0x00
#define SCSI_MSG_NOP              0x08
/** @} */

/** @name Opcodes used by the helpers */
/** @{ */
#define SCSI_OP_TEST_UNIT_READY 0x00
#define SCSI_OP_REQUEST_SENSE   0x03
#define SCSI_OP_INQUIRY         0x12
/** @} */

#define SCSI_INQUIRY_LEN 36
#define SCSI_SENSE_LEN   18

/** How a data-phase primitive moves bytes. */
enum scsi_xfer_mode {
	/** Software REQ/ACK handshake per byte (always available). */
	SCSI_XFER_PIO = 0,
	/** Hardware handshake ("pseudo-DMA"), polling DRQ per byte. */
	SCSI_XFER_PDMA,
	/**
	 * Pseudo-DMA without DRQ polling after the first byte (Mac "blind"
	 * mode). Only use when the target is known to deliver exactly the
	 * requested number of bytes. Falls back to @ref SCSI_XFER_PDMA or
	 * @ref SCSI_XFER_PIO when not enabled in Kconfig.
	 */
	SCSI_XFER_BLIND,
	/** Driver default (Kconfig). */
	SCSI_XFER_AUTO,
};

enum scsi_dir {
	SCSI_DIR_NONE = 0,
	SCSI_DIR_IN,
	SCSI_DIR_OUT,
};

struct scsi_xfer;

/**
 * Data-phase callback.
 *
 * Called with the bus in DATA IN or DATA OUT (@p phase) and REQ asserted.
 * It may move any number of bytes with the primitives, and must return when
 * the target leaves the data phase (scsi_wait_phase() returns another phase)
 * or when it has moved everything it wants (the host then drains / pads the
 * rest). Return 0 or a negative errno to abort the transaction (the host
 * resets the bus).
 */
typedef int (*scsi_data_phase_cb)(const struct device *host, struct scsi_xfer *x, int phase);

/** One SCSI command transaction. */
struct scsi_xfer {
	/* --- request --- */
	uint8_t target;          /**< SCSI ID 0..7 (not the host ID) */
	uint8_t cdb_len;         /**< 6, 10 or 12 */
	const uint8_t *cdb;
	enum scsi_dir dir;       /**< expected data direction (informational) */
	void *buf;               /**< data buffer for the default data phase */
	size_t len;              /**< size of @ref buf */
	enum scsi_xfer_mode mode;/**< mode for the default data phase */
	uint32_t timeout_ms;     /**< per-phase timeout, 0 = driver default */
	scsi_data_phase_cb data_phase; /**< optional, overrides buf/len */
	void *user;              /**< for the callback */
	uint8_t *sense;          /**< optional: auto REQUEST SENSE on CHECK CONDITION */
	uint8_t sense_len;

	/* --- results --- */
	uint8_t status;          /**< status byte, SCSI_STATUS_INVALID if none */
	uint8_t msg;             /**< last MESSAGE IN byte */
	bool sense_valid;        /**< @ref sense was filled */
	size_t moved;            /**< bytes moved in the default data phase */
	size_t overrun;          /**< extra DATA IN bytes discarded / DATA OUT bytes padded */
};

/** Host statistics (for shells and fault-injection tests). */
struct scsi_host_stats {
	uint32_t commands;
	uint32_t sel_timeouts;
	uint32_t arb_lost;
	uint32_t phase_errors;
	uint32_t timeouts;
	uint32_t bus_resets;     /**< resets issued or observed */
	uint32_t check_conditions;
};

/** Driver API implemented by SCSI host controllers. */
struct scsi_host_api {
	int (*transfer)(const struct device *dev, struct scsi_xfer *x);
	int (*bus_reset)(const struct device *dev);
	int (*lock)(const struct device *dev, k_timeout_t timeout);
	void (*unlock)(const struct device *dev);
	int (*wait_phase)(const struct device *dev, uint32_t timeout_us);
	int (*data_in)(const struct device *dev, void *buf, size_t n, enum scsi_xfer_mode mode);
	int (*data_out)(const struct device *dev, const void *buf, size_t n,
			enum scsi_xfer_mode mode);
	uint8_t (*host_id)(const struct device *dev);
	const struct scsi_host_stats *(*stats)(const struct device *dev);
};

/**
 * @brief Run one command. Takes the bus lock for the duration.
 *
 * @retval 0 the target completed the command; check @ref scsi_xfer.status.
 * @retval -ENODEV selection timed out (no target at that ID).
 * @retval -EBUSY arbitration failed / bus never became free.
 * @retval -ETIMEDOUT a phase timed out (the bus was reset).
 * @retval -EIO protocol error, unexpected bus free (the bus was reset).
 */
static inline int scsi_transfer(const struct device *host, struct scsi_xfer *x)
{
	const struct scsi_host_api *api = host->api;

	return api->transfer(host, x);
}

/** Assert RST, wait for targets to recover. Counts in @ref scsi_host_stats.bus_resets. */
static inline int scsi_bus_reset(const struct device *host)
{
	const struct scsi_host_api *api = host->api;

	return api->bus_reset(host);
}

/** Lock the bus for a multi-command sequence (recursive, thread context only). */
static inline int scsi_lock(const struct device *host, k_timeout_t timeout)
{
	const struct scsi_host_api *api = host->api;

	return api->lock(host, timeout);
}

static inline void scsi_unlock(const struct device *host)
{
	const struct scsi_host_api *api = host->api;

	api->unlock(host);
}

/**
 * @brief Wait for REQ and return the current phase (data-phase callbacks only).
 * @return phase (0..7), -ENOTCONN on bus free, -ETIMEDOUT.
 */
static inline int scsi_wait_phase(const struct device *host, uint32_t timeout_us)
{
	const struct scsi_host_api *api = host->api;

	return api->wait_phase(host, timeout_us);
}

/**
 * @brief Read up to @p n bytes while the target stays in DATA IN.
 * @param buf destination, or NULL to discard.
 * @return bytes moved (< n when the target changed phase), or negative errno.
 */
static inline int scsi_data_in(const struct device *host, void *buf, size_t n,
			       enum scsi_xfer_mode mode)
{
	const struct scsi_host_api *api = host->api;

	return api->data_in(host, buf, n, mode);
}

/**
 * @brief Write up to @p n bytes while the target stays in DATA OUT.
 * @param buf source, or NULL to send zeros.
 * @return bytes moved (< n when the target changed phase), or negative errno.
 */
static inline int scsi_data_out(const struct device *host, const void *buf, size_t n,
				enum scsi_xfer_mode mode)
{
	const struct scsi_host_api *api = host->api;

	return api->data_out(host, buf, n, mode);
}

static inline uint8_t scsi_host_id(const struct device *host)
{
	const struct scsi_host_api *api = host->api;

	return api->host_id(host);
}

static inline const struct scsi_host_stats *scsi_host_get_stats(const struct device *host)
{
	const struct scsi_host_api *api = host->api;

	return api->stats(host);
}

/** Parsed standard INQUIRY data. Strings are NUL-terminated, trailing blanks stripped. */
struct scsi_inquiry_data {
	uint8_t peripheral;      /**< byte 0: qualifier << 5 | device type */
	uint8_t version;         /**< byte 2 */
	char vendor[9];
	char product[17];
	char revision[5];
};

/** Fill a 6-byte CDB. */
static inline void scsi_cdb6(uint8_t cdb[6], uint8_t op, uint8_t b1, uint8_t b2, uint16_t len,
			     uint8_t ctrl)
{
	cdb[0] = op;
	cdb[1] = b1;
	cdb[2] = b2;
	cdb[3] = (uint8_t)(len >> 8);
	cdb[4] = (uint8_t)len;
	cdb[5] = ctrl;
}

/**
 * Convenience: run a 6-byte-CDB command with a flat buffer.
 *
 * @return 0 on GOOD status, -EIO on CHECK CONDITION (sense read and
 *         discarded) or other status, or a transport error from
 *         scsi_transfer().
 */
int scsi_simple_cmd(const struct device *host, uint8_t target, const uint8_t *cdb,
		    uint8_t cdb_len, enum scsi_dir dir, void *buf, size_t len, size_t *moved);

/** INQUIRY (36 bytes) and parse it. */
int scsi_inquiry(const struct device *host, uint8_t target, struct scsi_inquiry_data *out);

/** REQUEST SENSE into @p sense (@p len up to 255). */
int scsi_request_sense(const struct device *host, uint8_t target, uint8_t *sense, uint8_t len);

/** TEST UNIT READY. */
int scsi_test_unit_ready(const struct device *host, uint8_t target);

/** Parse raw INQUIRY bytes (at least 36). */
void scsi_inquiry_parse(const uint8_t *raw, size_t len, struct scsi_inquiry_data *out);

#ifdef __cplusplus
}
#endif

#endif /* MAC_SCSI_H_ */
