/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief DaynaPORT SCSI/Link driver API (BlueSCSI v2 dialect).
 *
 * Protocol reference: BlueSCSI-v2 lib/SCSI2SD/src/firmware/network.c and
 * network.h at tag v2026.08.17 (commit 4d0f96fe, ISC licence). The line
 * numbers cited in this module refer to that tag.
 */

#ifndef MAC_DAYNAPORT_H_
#define MAC_DAYNAPORT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @name Opcodes (network.c:223-477) */
/** @{ */
#define DAYNA_OP_READ       0x08 /**< read packets (DATA IN, framed) */
#define DAYNA_OP_GET_MAC    0x09 /**< MAC + 3 counters, 18 bytes */
#define DAYNA_OP_WRITE      0x0a /**< write packet(s) (DATA OUT) */
#define DAYNA_OP_SET_MODE   0x0c /**< ignored by BlueSCSI */
#define DAYNA_OP_MULTICAST  0x0d /**< add multicast address (DATA OUT) */
#define DAYNA_OP_ENABLE     0x0e /**< cdb[5] bit 7: enable(1)/disable(0) */
#define DAYNA_OP_WIFI       0x1c /**< BlueSCSI vendor commands, cdb[1] = sub */
/** @} */

/** @name READ(6) framing (network.c:241-331) */
/** @{ */
#define DAYNA_RX_HDR_LEN     6    /**< [len_hi, len_lo, 0, 0, 0, flags] */
#define DAYNA_RX_FLAG_MORE   0x10 /**< flags: more packets follow in this READ */
#define DAYNA_FCS_LEN        4    /**< CRC32 appended (little-endian), included in len */
#define DAYNA_RX_MIN_LEN     (60 + DAYNA_FCS_LEN) /**< BlueSCSI pads frames to 60 */
#define DAYNA_RX_MAX_LEN     1520 /**< NETWORK_PACKET_MAX_SIZE (network.h:30) */
#define DAYNA_SCSI_PKT_MAX   1524 /**< DAYNAPORT_SCSI_PACKET_MAX (network.h:34) */
/** cdb[5] for READ: 0xC0 = multi-packet ("blind") mode, 0x80 = one packet (network.c:227-232) */
#define DAYNA_READ_MULTI     0xc0
#define DAYNA_READ_SINGLE    0x80
/** @} */

/** @name WRITE(6) framing (network.c:349-402) */
/** @{ */
#define DAYNA_TX_HDR_LEN     4    /**< [len_hi, len_lo, 0, 0] per frame, len 0 ends */
#define DAYNA_TX_MIN_LEN     60
#define DAYNA_TX_MAX_LEN     1520
#define DAYNA_WRITE_FRAMED   0x80 /**< cdb[5] != 0: framed mode */
/** @} */

/** @name WiFi vendor commands (network.h:43-68) */
/** @{ */
#define DAYNA_WIFI_SCAN          0x01
#define DAYNA_WIFI_COMPLETE      0x02
#define DAYNA_WIFI_SCAN_RESULTS  0x03
#define DAYNA_WIFI_INFO          0x04
#define DAYNA_WIFI_JOIN          0x05
#define DAYNA_WIFI_ENTRY_LEN     74  /**< packed wifi_network_entry */
#define DAYNA_WIFI_JOIN_LEN      130 /**< packed wifi_join_request */
#define DAYNA_WIFI_MAX_NETS      10
#define DAYNA_WIFI_SSID_MAX      64
#define DAYNA_WIFI_KEY_MAX       64
#define DAYNA_WIFI_FLAG_AUTH     0x01
/** @} */

/** One WiFi network (decoded wifi_network_entry). */
struct dayna_wifi_net {
	char ssid[DAYNA_WIFI_SSID_MAX + 1];
	uint8_t bssid[6];
	int8_t rssi;
	uint8_t channel;
	uint8_t flags;
};

/** Driver counters (always kept, independent of CONFIG_NET_STATISTICS). */
struct dayna_counters {
	uint32_t rx_packets, tx_packets;
	uint32_t rx_bytes, tx_bytes;
	uint32_t rx_errors, tx_errors;
	uint32_t rx_dropped;       /**< no net_pkt available */
	uint32_t rx_frame_errors;  /**< bad header length / truncated packet */
	uint32_t rx_crc_errors;    /**< only with CONFIG_ETH_DAYNAPORT_CHECK_CRC */
	uint32_t reads;            /**< READ(6) commands issued */
	uint32_t empty_reads;
	uint32_t multi_reads;      /**< READs that returned > 1 packet */
	uint32_t reenables;        /**< re-enable after a bus reset */
	uint32_t max_per_read;
	uint32_t rx_bcast;         /**< received broadcast/multicast frames */
	uint32_t rx_ucast_own;     /**< received unicast frames to our MAC */
	uint32_t rx_ucast_other;   /**< received unicast frames to another MAC */
	uint32_t rx_arp;           /**< received ARP frames (any destination) */
	uint32_t tx_arp;           /**< sent ARP frames */
};

/** Device state for shells. */
struct dayna_status {
	bool present;
	bool enabled;
	bool carrier;
	bool wifi_supported;
	uint8_t scsi_id;
	uint8_t mac[6];
	char revision[5];
	struct dayna_counters cnt;
};

int dayna_get_status(const struct device *dev, struct dayna_status *st);

/** Read the MAC address from the device (opcode 0x09). */
int dayna_read_mac(const struct device *dev, uint8_t mac[6]);

/** Enable/disable the interface (0x0E). Enabling flushes the device's RX queue. */
int dayna_set_enabled(const struct device *dev, bool enable);

/** Add a multicast address to the device filter (0x0D). */
int dayna_add_multicast(const struct device *dev, const uint8_t mac[6]);

/** WiFi INFO: current network (SSID empty when not associated). */
int dayna_wifi_info(const struct device *dev, struct dayna_wifi_net *out);

/** WiFi SCAN start. @return 0 if started, -EIO if the device refused. */
int dayna_wifi_scan_start(const struct device *dev);

/** @return 1 when the scan has finished, 0 while running, negative on error. */
int dayna_wifi_scan_complete(const struct device *dev);

/** Scan results. @return number of entries stored in @p out (<= @p max). */
int dayna_wifi_scan_results(const struct device *dev, struct dayna_wifi_net *out, size_t max);

/** Start, wait for completion (polling every 100 ms) and fetch results. */
int dayna_wifi_scan(const struct device *dev, struct dayna_wifi_net *out, size_t max,
		    k_timeout_t timeout);

/** Join a network (asynchronous on the device). @p key may be NULL/"" for open. */
int dayna_wifi_join(const struct device *dev, const char *ssid, const char *key,
		    uint8_t channel);

/* ---- framing helpers (exposed for tests) ---- */

/** Decode one packed 74-byte wifi_network_entry (network.h:43-51). */
void dayna_wifi_entry_decode(const uint8_t *raw, struct dayna_wifi_net *out);

/** Encode a 130-byte wifi_join_request (network.h:56-61). */
void dayna_wifi_join_encode(uint8_t out[DAYNA_WIFI_JOIN_LEN], const char *ssid, const char *key,
			    uint8_t channel);

/** Length field of a READ packet header (big-endian, includes the 4 FCS bytes). */
static inline uint16_t dayna_rx_hdr_len(const uint8_t hdr[DAYNA_RX_HDR_LEN])
{
	return sys_get_be16(hdr);
}

#ifdef __cplusplus
}
#endif

#endif /* MAC_DAYNAPORT_H_ */
