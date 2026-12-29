/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * DaynaPORT SCSI/Link Ethernet driver, BlueSCSI v2 dialect.
 *
 * Protocol (BlueSCSI-v2 tag v2026.08.17, lib/SCSI2SD/src/firmware/):
 *  - INQUIRY: type 0x03, vendor "Dayna", product "SCSI/Link", rev "2.0f"
 *    (src/BlueSCSI_config.h:110, inquiry.c:223-226, 339-342).
 *  - 0x09: 18 bytes, MAC in 0..5 then three zero counters (network.c:338-347).
 *    The length is fixed; the host must accept 18 bytes whatever it asked for.
 *  - 0x0E: cdb[5] & 0x80 enables and flushes the RX queue (network.c:426-439).
 *  - 0x0D: DATA OUT of cdb[3..4] bytes, first 6 = multicast MAC (network.c:409-424).
 *  - 0x0A WRITE: cdb[5] == 0 -> one frame of cdb[3..4] bytes; otherwise
 *    framed: repeat {4-byte header len_hi len_lo x x, len bytes} until a
 *    header with len 0; len clamped to 1520 (network.c:349-402).
 *  - 0x08 READ (network.c:224-336): alloc length size = cdb[3..4];
 *    size == 1 -> CHECK CONDITION. Empty queue -> 6 zero bytes. Otherwise
 *    one or more packets, each {6-byte header: len_hi len_lo 0 0 0 flags}
 *    {len bytes = frame padded to >= 60 + CRC32 little-endian}
 *    (enqueue: network.c:482-520). More packets follow only if
 *    cdb[5] & 0x40 (multi mode), the queue is not empty,
 *    total + 1524 + 6 <= size, and total < 2 * 1530 (lines 264-298);
 *    flags = 0x10 when another packet follows (line 305). The first
 *    packet is sent even when it exceeds the allocation length: the device
 *    does not truncate to the requested length. 75 us pause after each
 *    header, 300 us between packets (lines 316, 329).
 *  - 0x1C: WiFi vendor commands (network.c:91-212, 455-476).
 *
 * The driver never trusts the "more" flag (Snow differs; docs/scsi-net.md
 * "Snow"): it keeps reading headers while the target stays in DATA IN.
 */

#define DT_DRV_COMPAT dayna_scsi_link

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/logging/log.h>

#include <mac/scsi.h>
#include <mac/daynaport.h>
#include <mac/entropy.h>

LOG_MODULE_REGISTER(eth_daynaport, CONFIG_ETH_DAYNAPORT_LOG_LEVEL);

#define DAYNA_PROBE_ID      0xff
/* fast polls after a TX (docs/scsi-net.md "The Ethernet driver") */
#define DAYNA_TX_FOLLOWUPS  8
#define DAYNA_TX_FOLLOWUP_MS 2
#define DAYNA_WARM_MS       500
#define DAYNA_COOL_MS       5000
#define DAYNA_WARM_POLL_MS  25
#define DAYNA_FAIL_LIMIT    3   /* consecutive transport errors -> re-probe */
/* Wait for the next packet header: BlueSCSI pauses 300 us between packets. */
#define DAYNA_GAP_TIMEOUT_US 100000

/*
 * Upper bound of packets in one READ(6) reply. BlueSCSI adds another
 * packet while total + 1530 <= alloc and total < 3060, where total counts
 * header + body of the packets sent so far and a body is >= 64 bytes
 * (60-byte padded frame + CRC, network.c:288-298, 495-507). So with
 * alloc >= 1530 at most (alloc - 1530) / 70 + 2 packets arrive; with a
 * smaller alloc exactly one. Snow sends up to 8 within the alloc length
 * (docs/scsi-net.md "Snow"), hence the floor of 8. Packets beyond the bound
 * would be drained and counted as rx_dropped.
 */
#define DAYNA_WIRE_MIN       (DAYNA_RX_HDR_LEN + DAYNA_RX_MIN_LEN)
#define DAYNA_FW_STEP        (DAYNA_SCSI_PKT_MAX + DAYNA_RX_HDR_LEN)
#define DAYNA_FW_MAX_PER_READ                                                                   \
	(CONFIG_ETH_DAYNAPORT_READ_ALLOC < DAYNA_FW_STEP                                         \
		 ? 1                                                                            \
		 : (CONFIG_ETH_DAYNAPORT_READ_ALLOC - DAYNA_FW_STEP) / DAYNA_WIRE_MIN + 2)
#define DAYNA_MAX_PER_READ MAX(8, DAYNA_FW_MAX_PER_READ)

#if defined(CONFIG_ETH_DAYNAPORT_RX_BLIND)
#define DAYNA_BODY_MODE SCSI_XFER_BLIND
#else
#define DAYNA_BODY_MODE SCSI_XFER_AUTO
#endif

struct dayna_config {
	const struct device *host;
	uint8_t id_cfg;
	uint8_t skip_ids;
	uint16_t poll_active_ms;
	uint16_t poll_idle_ms;
	bool has_local_mac;
	uint8_t local_mac[6];
};

struct dayna_data {
	const struct device *dev;
	struct net_if *iface;
	uint8_t mac[6];
	uint8_t id;
	bool present;
	bool enabled;
	bool carrier;
	bool wifi_supported;
	bool wifi_checked;
	bool wifi_absent;   /* 0x1C failed repeatedly: firmware without WiFi */
	uint8_t wifi_fail;
	char revision[5];
	uint32_t host_resets;
	uint8_t fails;
	uint8_t tx_followups;
	int64_t last_traffic;
	int64_t next_info;
	struct dayna_counters cnt;
#if defined(CONFIG_NET_STATISTICS_ETHERNET)
	struct net_stats_eth stats;
#endif
	/* RX: packets collected during one READ, delivered after unlock */
	struct net_pkt *rxq[DAYNA_MAX_PER_READ];
	uint8_t rxn;
	struct k_sem kick;
	struct k_thread thread;
	K_KERNEL_STACK_MEMBER(stack, CONFIG_ETH_DAYNAPORT_RX_STACK_SIZE);
};

/* ---------------------------------------------------------------------- */
/* Commands                                                                */

static int dayna_cmd(const struct device *dev, const uint8_t cdb[6], enum scsi_dir dir,
		     void *buf, size_t len, size_t *moved)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;

	return scsi_simple_cmd(cfg->host, d->id, cdb, 6, dir, buf, len, moved);
}

int dayna_read_mac(const struct device *dev, uint8_t mac[6])
{
	uint8_t cdb[6];
	uint8_t buf[18];
	size_t moved = 0;
	int ret;

	scsi_cdb6(cdb, DAYNA_OP_GET_MAC, 0, 0, sizeof(buf), 0);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_IN, buf, sizeof(buf), &moved);
	if (ret < 0) {
		return ret;
	}
	if (moved < 6) {
		return -EIO;
	}
	memcpy(mac, buf, 6);
	return 0;
}

int dayna_set_enabled(const struct device *dev, bool enable)
{
	struct dayna_data *d = dev->data;
	uint8_t cdb[6];
	int ret;

	scsi_cdb6(cdb, DAYNA_OP_ENABLE, 0, 0, 0, enable ? 0x80 : 0x00);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_NONE, NULL, 0, NULL);
	if (ret == -EIO) {
		/* CHECK CONDITION (e.g. unit attention): sense was read, retry once */
		ret = dayna_cmd(dev, cdb, SCSI_DIR_NONE, NULL, 0, NULL);
	}
	if (ret == 0) {
		d->enabled = enable;
	}
	return ret;
}

int dayna_add_multicast(const struct device *dev, const uint8_t mac[6])
{
	uint8_t cdb[6];
	uint8_t buf[6];

	memcpy(buf, mac, 6);
	scsi_cdb6(cdb, DAYNA_OP_MULTICAST, 0, 0, 6, 0);
	return dayna_cmd(dev, cdb, SCSI_DIR_OUT, buf, 6, NULL);
}

int dayna_wifi_info(const struct device *dev, struct dayna_wifi_net *out)
{
	uint8_t cdb[6];
	uint8_t buf[2 + DAYNA_WIFI_ENTRY_LEN];
	size_t moved = 0;
	int ret;

	scsi_cdb6(cdb, DAYNA_OP_WIFI, DAYNA_WIFI_INFO, 0, sizeof(buf), 0);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_IN, buf, sizeof(buf), &moved);
	if (ret < 0) {
		return ret;
	}
	if (moved < sizeof(buf) || sys_get_be16(buf) < DAYNA_WIFI_ENTRY_LEN) {
		return -EIO;
	}
	dayna_wifi_entry_decode(&buf[2], out);
	return 0;
}

int dayna_wifi_scan_start(const struct device *dev)
{
	uint8_t cdb[6];
	uint8_t r = 0;
	size_t moved = 0;
	int ret;

	scsi_cdb6(cdb, DAYNA_OP_WIFI, DAYNA_WIFI_SCAN, 0, 1, 0);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_IN, &r, 1, &moved);
	if (ret < 0) {
		return ret;
	}
	/* 1 = started, else a negative int8 from the platform (network.c:91-98) */
	return (moved == 1 && r == 1) ? 0 : -EIO;
}

int dayna_wifi_scan_complete(const struct device *dev)
{
	uint8_t cdb[6];
	uint8_t r = 0;
	size_t moved = 0;
	int ret;

	scsi_cdb6(cdb, DAYNA_OP_WIFI, DAYNA_WIFI_COMPLETE, 0, 1, 0);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_IN, &r, 1, &moved);
	if (ret < 0) {
		return ret;
	}
	return moved == 1 ? (r == 1) : -EIO;
}

int dayna_wifi_scan_results(const struct device *dev, struct dayna_wifi_net *out, size_t max)
{
	static uint8_t buf[2 + DAYNA_WIFI_ENTRY_LEN * DAYNA_WIFI_MAX_NETS];
	static K_MUTEX_DEFINE(buf_lock);
	uint8_t cdb[6];
	size_t moved = 0;
	size_t n, bytes;
	int ret;

	(void)k_mutex_lock(&buf_lock, K_FOREVER);
	scsi_cdb6(cdb, DAYNA_OP_WIFI, DAYNA_WIFI_SCAN_RESULTS, 0, sizeof(buf), 0);
	ret = dayna_cmd(dev, cdb, SCSI_DIR_IN, buf, sizeof(buf), &moved);
	if (ret == -EIO) {
		/* CHECK CONDITION: scan not finished (network.c:111-118) */
		ret = -EAGAIN;
	}
	if (ret < 0) {
		goto out;
	}
	if (moved < 2) {
		ret = -EIO;
		goto out;
	}
	bytes = MIN((size_t)sys_get_be16(buf), moved - 2);
	n = MIN(bytes / DAYNA_WIFI_ENTRY_LEN, max);
	for (size_t i = 0; i < n; i++) {
		dayna_wifi_entry_decode(&buf[2 + i * DAYNA_WIFI_ENTRY_LEN], &out[i]);
	}
	ret = (int)n;
out:
	k_mutex_unlock(&buf_lock);
	return ret;
}

int dayna_wifi_scan(const struct device *dev, struct dayna_wifi_net *out, size_t max,
		    k_timeout_t timeout)
{
	k_timepoint_t end = sys_timepoint_calc(timeout);
	int ret = dayna_wifi_scan_start(dev);

	if (ret < 0) {
		return ret;
	}
	for (;;) {
		ret = dayna_wifi_scan_complete(dev);
		if (ret < 0) {
			return ret;
		}
		if (ret == 1) {
			break;
		}
		if (sys_timepoint_expired(end)) {
			return -ETIMEDOUT;
		}
		k_msleep(100);
	}
	return dayna_wifi_scan_results(dev, out, max);
}

int dayna_wifi_join(const struct device *dev, const char *ssid, const char *key,
		    uint8_t channel)
{
	uint8_t cdb[6];
	uint8_t req[DAYNA_WIFI_JOIN_LEN];

	if (ssid == NULL || ssid[0] == '\0') {
		return -EINVAL;
	}
	dayna_wifi_join_encode(req, ssid, key, channel);
	/* the size field must be exactly sizeof(wifi_join_request) (network.c:196) */
	scsi_cdb6(cdb, DAYNA_OP_WIFI, DAYNA_WIFI_JOIN, 0, DAYNA_WIFI_JOIN_LEN, 0);
	return dayna_cmd(dev, cdb, SCSI_DIR_OUT, req, sizeof(req), NULL);
}

int dayna_get_status(const struct device *dev, struct dayna_status *st)
{
	struct dayna_data *d = dev->data;

	st->present = d->present;
	st->enabled = d->enabled;
	st->carrier = d->carrier;
	st->wifi_supported = d->wifi_supported;
	st->scsi_id = d->id;
	memcpy(st->mac, d->mac, 6);
	memcpy(st->revision, d->revision, sizeof(st->revision));
	st->cnt = d->cnt;
	return 0;
}

/* ---------------------------------------------------------------------- */
/* Probe                                                                   */

static bool dayna_is_dayna(const struct scsi_inquiry_data *inq)
{
	return strncmp(inq->vendor, "Dayna", 5) == 0 && strncmp(inq->product, "SCSI/Link", 9) == 0;
}

static bool mac_valid(const uint8_t mac[6])
{
	static const uint8_t zero[6];

	return memcmp(mac, zero, 6) != 0 && !(mac[0] & 0x01);
}

static int dayna_probe(const struct device *dev)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;
	const uint8_t host_id = scsi_host_id(cfg->host);
	struct scsi_inquiry_data inq;
	uint8_t mac[6];
	int ret = -ENODEV;

	for (int id = 7; id >= 0; id--) {
		if (cfg->id_cfg != DAYNA_PROBE_ID) {
			if (id != cfg->id_cfg) {
				continue;
			}
		} else if (id == 7 || id == host_id || (cfg->skip_ids & BIT(id))) {
			continue;
		}
		ret = scsi_inquiry(cfg->host, id, &inq);
		if (ret == 0 && dayna_is_dayna(&inq)) {
			d->id = id;
			memcpy(d->revision, inq.revision, sizeof(d->revision));
			break;
		}
		if (ret == 0) {
			LOG_DBG("id %d: %s %s is not a DaynaPORT", id, inq.vendor, inq.product);
			ret = -ENODEV;
		}
	}
	if (ret < 0) {
		return ret;
	}

	if (dayna_read_mac(dev, mac) == 0 && mac_valid(mac)) {
		memcpy(d->mac, mac, 6);
	} else if (cfg->has_local_mac && mac_valid(cfg->local_mac)) {
		memcpy(d->mac, cfg->local_mac, 6);
	} else if (!mac_valid(d->mac)) {
		sys_rand_get(d->mac, 6);
		d->mac[0] = (d->mac[0] & 0xfe) | 0x02; /* unicast, locally administered */
	}

	mac_entropy_add(d->mac, 6); /* per-machine */
	d->wifi_absent = false;
	d->wifi_fail = 0;

	ret = dayna_set_enabled(dev, true);
	if (ret < 0) {
		LOG_ERR("id %u: enable failed (%d)", d->id, ret);
		return ret;
	}
	d->present = true;
	d->fails = 0;
	d->host_resets = scsi_host_get_stats(cfg->host)->bus_resets;
	LOG_INF("DaynaPORT at SCSI ID %u rev %s, MAC %02x:%02x:%02x:%02x:%02x:%02x", d->id,
		d->revision, d->mac[0], d->mac[1], d->mac[2], d->mac[3], d->mac[4], d->mac[5]);
	return 0;
}

static void dayna_set_carrier(struct dayna_data *d, bool on)
{
	if (d->iface == NULL || on == d->carrier) {
		return;
	}
	d->carrier = on;
	if (on) {
		net_eth_carrier_on(d->iface);
	} else {
		net_eth_carrier_off(d->iface);
	}
	LOG_INF("carrier %s", on ? "on" : "off");
}

static void dayna_update_carrier(const struct device *dev)
{
	struct dayna_data *d = dev->data;
	bool on = d->present && d->enabled;

	if (on && IS_ENABLED(CONFIG_ETH_DAYNAPORT_WIFI_CARRIER) && !d->wifi_absent) {
		struct dayna_wifi_net w;
		int ret = dayna_wifi_info(dev, &w);

		if (ret == 0) {
			d->wifi_supported = true;
			d->wifi_fail = 0;
			on = w.ssid[0] != '\0';
		} else if (!d->wifi_supported) {
			/*
			 * Old firmware, wired adapters or emulators (Snow) do
			 * not implement 0x1C: assume the link is up and stop
			 * asking after a few attempts.
			 */
			on = true;
			if (++d->wifi_fail >= 3U) {
				d->wifi_absent = true;
				LOG_INF("no WiFi vendor command (0x1C): carrier follows enable");
			}
		} else {
			on = d->carrier; /* transient error: keep state */
		}
		d->wifi_checked = true;
	}
	dayna_set_carrier(d, on);
}

/* ---------------------------------------------------------------------- */
/* RX                                                                      */

static int dayna_read_body(const struct device *host, struct dayna_data *d, uint16_t len)
{
	const uint16_t frame_len = len - DAYNA_FCS_LEN;
	struct net_pkt *pkt = NULL;
	struct net_buf *b;
	uint8_t fcs[DAYNA_FCS_LEN];
	size_t left = frame_len;
	bool ok = true;
	int r;

	if (d->rxn < ARRAY_SIZE(d->rxq) && d->iface != NULL) {
		pkt = net_pkt_rx_alloc_with_buffer(d->iface, frame_len, NET_AF_UNSPEC, 0,
						   K_NO_WAIT);
	}
	if (pkt == NULL) {
		d->cnt.rx_dropped++;
		r = scsi_data_in(host, NULL, len, SCSI_XFER_AUTO);
		return r < 0 ? r : (r == len ? 1 : 0);
	}

	for (b = pkt->buffer; left > 0 && b != NULL; b = b->frags) {
		size_t n = MIN(left, net_buf_tailroom(b));

		if (n == 0) {
			continue;
		}
		r = scsi_data_in(host, net_buf_tail(b), n, DAYNA_BODY_MODE);
		if (r < 0) {
			net_pkt_unref(pkt);
			return r;
		}
		net_buf_add(b, r);
		left -= r;
		if ((size_t)r < n) {
			break;
		}
	}
	if (left > 0) {
		ok = false;
	} else {
		r = scsi_data_in(host, fcs, sizeof(fcs), SCSI_XFER_PIO);
		if (r < 0) {
			net_pkt_unref(pkt);
			return r;
		}
		if (r < (int)sizeof(fcs)) {
			ok = false;
		}
	}
	if (!ok) {
		d->cnt.rx_frame_errors++;
		net_pkt_unref(pkt);
		return 0;
	}

#if defined(CONFIG_ETH_DAYNAPORT_CHECK_CRC)
	{
		uint32_t crc = 0;

		/* same CRC as BlueSCSI's crc32() (network.c:78-89) */
		for (b = pkt->buffer; b != NULL; b = b->frags) {
			crc = crc32_ieee_update(crc, b->data, b->len);
		}
		if (crc != sys_get_le32(fcs)) {
			d->cnt.rx_crc_errors++;
			net_pkt_unref(pkt);
			return 1; /* framing is intact, keep going */
		}
	}
#endif

	if (pkt->buffer->len >= 14U) {
		const uint8_t *f = pkt->buffer->data;

		if ((f[0] & 0x01U) != 0U) {
			d->cnt.rx_bcast++;
		} else if (memcmp(f, d->mac, 6) == 0) {
			d->cnt.rx_ucast_own++;
		} else {
			d->cnt.rx_ucast_other++;
		}
		if (f[12] == 0x08U && f[13] == 0x06U) {
			d->cnt.rx_arp++;
		}
	}
	d->rxq[d->rxn++] = pkt;
	d->cnt.rx_bytes += frame_len;
	return 1;
}

/* Data-phase callback for READ(6): parse 1..N framed packets. */
static int dayna_read_cb(const struct device *host, struct scsi_xfer *x, int phase)
{
	const struct device *dev = x->user;
	struct dayna_data *d = dev->data;
	uint8_t hdr[DAYNA_RX_HDR_LEN];
	int r;

	if (phase != SCSI_PHASE_DATA_IN) {
		return 0;
	}

	for (;;) {
		uint16_t len;

		r = scsi_data_in(host, hdr, sizeof(hdr), SCSI_XFER_PIO);
		if (r < 0) {
			return r;
		}
		if (r < (int)sizeof(hdr)) {
			if (r > 0) {
				d->cnt.rx_frame_errors++;
			}
			return 0;
		}
		len = dayna_rx_hdr_len(hdr);
		if (len == 0) {
			/* empty queue: one all-zero header (network.c:241-260) */
			return 0;
		}
		if (len < 14 + DAYNA_FCS_LEN || len > DAYNA_RX_MAX_LEN + DAYNA_FCS_LEN) {
			/* lost framing: let the host drain the rest */
			LOG_WRN("bad RX length %u", len);
			d->cnt.rx_frame_errors++;
			return 0;
		}
		r = dayna_read_body(host, d, len);
		if (r <= 0) {
			return r;
		}
		/* Do not trust flags & 0x10: read on while still in DATA IN. */
		r = scsi_wait_phase(host, DAYNA_GAP_TIMEOUT_US);
		if (r != SCSI_PHASE_DATA_IN) {
			return r < 0 && r != -ENOTCONN ? r : 0;
		}
	}
}

static void dayna_flush_rxq(struct dayna_data *d, bool deliver)
{
	for (uint8_t i = 0; i < d->rxn; i++) {
		struct net_pkt *pkt = d->rxq[i];

		d->rxq[i] = NULL;
		mac_entropy_add_timing(net_pkt_get_len(pkt));
		if (deliver && net_recv_data(d->iface, pkt) == 0) {
			d->cnt.rx_packets++;
		} else {
			if (deliver) {
				d->cnt.rx_errors++;
			}
			net_pkt_unref(pkt);
		}
	}
	d->rxn = 0;
}

/* One READ(6). Returns number of packets delivered, or negative errno. */
static int dayna_poll_once(const struct device *dev)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;
	uint8_t cdb[6];
	struct scsi_xfer x = {
		.target = d->id,
		.cdb = cdb,
		.cdb_len = 6,
		.dir = SCSI_DIR_IN,
		.data_phase = dayna_read_cb,
		.user = (void *)dev,
	};
	int ret, n;

	scsi_cdb6(cdb, DAYNA_OP_READ, 0, 0, CONFIG_ETH_DAYNAPORT_READ_ALLOC,
		  IS_ENABLED(CONFIG_ETH_DAYNAPORT_MULTI_PACKET) ? DAYNA_READ_MULTI
								: DAYNA_READ_SINGLE);
	d->rxn = 0;
	ret = scsi_transfer(cfg->host, &x);
	d->cnt.reads++;
	n = d->rxn;

	if (ret < 0 || x.status != SCSI_STATUS_GOOD) {
		d->cnt.rx_errors++;
		dayna_flush_rxq(d, false);
		LOG_DBG("READ failed: %d status %02x", ret, x.status);
		return ret < 0 ? ret : -EIO;
	}
	if (x.overrun) {
		d->cnt.rx_frame_errors++;
	}
	if (n == 0) {
		d->cnt.empty_reads++;
	} else if (n > 1) {
		d->cnt.multi_reads++;
	}
	if ((uint32_t)n > d->cnt.max_per_read) {
		d->cnt.max_per_read = n;
	}
	/* bus released: now hand the packets to the stack (may call send()) */
	dayna_flush_rxq(d, true);
	return n;
}

static k_timeout_t dayna_next_wait(const struct device *dev, int got)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;
	int64_t idle;

	if (got > 0) {
		return K_NO_WAIT;
	}
	if (d->tx_followups > 0) {
		d->tx_followups--;
		return K_MSEC(DAYNA_TX_FOLLOWUP_MS);
	}
	idle = k_uptime_get() - d->last_traffic;
	if (idle < DAYNA_WARM_MS) {
		return K_MSEC(cfg->poll_active_ms);
	}
	if (idle < DAYNA_COOL_MS) {
		return K_MSEC(MIN(DAYNA_WARM_POLL_MS, cfg->poll_idle_ms));
	}
	return K_MSEC(cfg->poll_idle_ms);
}

static void dayna_apply_mac(struct dayna_data *d, const uint8_t old[6])
{
	if (d->iface == NULL || memcmp(old, d->mac, 6) == 0) {
		return;
	}
	(void)net_if_down(d->iface);
	(void)net_if_set_link_addr(d->iface, d->mac, 6, NET_LINK_ETHERNET);
	(void)net_if_up(d->iface);
}

static void dayna_rx_thread(void *p1, void *p2, void *p3)
{
	const struct device *dev = p1;
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;
	k_timeout_t wait = K_NO_WAIT;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		int got = 0;
		uint32_t resets;

		(void)k_sem_take(&d->kick, wait);

		if (!d->present) {
			uint8_t old[6];

			memcpy(old, d->mac, 6);
			if (dayna_probe(dev) < 0) {
				wait = K_MSEC(CONFIG_ETH_DAYNAPORT_REPROBE_MS);
				continue;
			}
			dayna_apply_mac(d, old);
			dayna_update_carrier(dev);
			d->next_info = k_uptime_get() + CONFIG_ETH_DAYNAPORT_WIFI_POLL_MS;
		}

		/* A bus reset may have cleared the device's enable state. */
		resets = scsi_host_get_stats(cfg->host)->bus_resets;
		if (resets != d->host_resets) {
			d->host_resets = resets;
			d->cnt.reenables++;
			(void)dayna_set_enabled(dev, true);
			d->host_resets = scsi_host_get_stats(cfg->host)->bus_resets;
		}

		if (!d->wifi_checked) {
			dayna_update_carrier(dev);
		}

		for (int round = 0; round < CONFIG_ETH_DAYNAPORT_READS_PER_ROUND; round++) {
			int n = dayna_poll_once(dev);

			if (n < 0) {
				if (++d->fails >= DAYNA_FAIL_LIMIT) {
					LOG_WRN("device not answering, re-probing");
					d->present = false;
					d->enabled = false;
					dayna_set_carrier(d, false);
				}
				break;
			}
			d->fails = 0;
			if (n == 0) {
				break;
			}
			got += n;
			d->last_traffic = k_uptime_get();
		}

		if (got == 0 && IS_ENABLED(CONFIG_ETH_DAYNAPORT_WIFI_CARRIER) && d->present &&
		    k_uptime_get() >= d->next_info) {
			dayna_update_carrier(dev);
			d->next_info = k_uptime_get() + CONFIG_ETH_DAYNAPORT_WIFI_POLL_MS;
		}

		wait = dayna_next_wait(dev, got);
		if (K_TIMEOUT_EQ(wait, K_NO_WAIT)) {
			k_yield();
		}
	}
}

/* ---------------------------------------------------------------------- */
/* TX                                                                      */

struct dayna_tx_ctx {
	struct net_pkt *pkt;
	uint16_t len;
	uint16_t padded;
	bool ok;
};

static int dayna_write_cb(const struct device *host, struct scsi_xfer *x, int phase)
{
	struct dayna_tx_ctx *t = x->user;
	uint8_t hdr[DAYNA_TX_HDR_LEN] = {0};
	struct net_buf *frag;
	size_t sent = 0;
	int r;

	if (phase != SCSI_PHASE_DATA_OUT) {
		return 0;
	}

	sys_put_be16(t->padded, hdr);
	r = scsi_data_out(host, hdr, sizeof(hdr), SCSI_XFER_PIO);
	if (r != (int)sizeof(hdr)) {
		return r < 0 ? r : 0;
	}
	for (frag = t->pkt->frags; frag != NULL; frag = frag->frags) {
		if (frag->len == 0) {
			continue;
		}
		r = scsi_data_out(host, frag->data, frag->len, SCSI_XFER_AUTO);
		if (r < 0) {
			return r;
		}
		sent += r;
		if (r != frag->len) {
			return 0;
		}
	}
	if (t->padded > sent) {
		r = scsi_data_out(host, NULL, t->padded - sent, SCSI_XFER_PIO);
		if (r < 0) {
			return r;
		}
		if ((size_t)r != t->padded - sent) {
			return 0;
		}
	}
	/* terminating header, len = 0 (network.c:371-376) */
	memset(hdr, 0, sizeof(hdr));
	r = scsi_data_out(host, hdr, sizeof(hdr), SCSI_XFER_PIO);
	if (r != (int)sizeof(hdr)) {
		return r < 0 ? r : 0;
	}
	t->ok = true;
	return 0;
}

static int dayna_send(const struct device *dev, struct net_pkt *pkt)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;
	struct dayna_tx_ctx t = {.pkt = pkt};
	uint8_t cdb[6];
	struct scsi_xfer x = {
		.cdb = cdb,
		.cdb_len = 6,
		.dir = SCSI_DIR_OUT,
		.data_phase = dayna_write_cb,
		.user = &t,
	};
	size_t len = net_pkt_get_len(pkt);
	int ret;

	if (!d->present || !d->enabled) {
		d->cnt.tx_errors++;
		return -ENETDOWN;
	}
	if (len == 0 || len > DAYNA_TX_MAX_LEN) {
		d->cnt.tx_errors++;
		return -EMSGSIZE;
	}
	t.len = len;
	t.padded = MAX(len, DAYNA_TX_MIN_LEN);
	x.target = d->id;
	/* framed mode; the CDB length field is ignored by BlueSCSI here */
	scsi_cdb6(cdb, DAYNA_OP_WRITE, 0, 0, t.padded, DAYNA_WRITE_FRAMED);

	ret = scsi_transfer(cfg->host, &x);
	if (ret < 0 || x.status != SCSI_STATUS_GOOD || !t.ok) {
		d->cnt.tx_errors++;
		LOG_DBG("TX failed: %d status %02x", ret, x.status);
		return ret < 0 ? ret : -EIO;
	}
	d->cnt.tx_packets++;
	d->cnt.tx_bytes += len;
	if (pkt->frags != NULL && pkt->frags->len >= 14U && pkt->frags->data[12] == 0x08U &&
	    pkt->frags->data[13] == 0x06U) {
		d->cnt.tx_arp++;
	}
	d->last_traffic = k_uptime_get();
	d->tx_followups = DAYNA_TX_FOLLOWUPS;
	k_sem_give(&d->kick);
	return 0;
}

/* ---------------------------------------------------------------------- */
/* Ethernet API                                                            */

static enum ethernet_hw_caps dayna_caps(const struct device *dev, struct net_if *iface)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(iface);
	return ETHERNET_LINK_10BASE | ETHERNET_HW_FILTERING;
}

static int dayna_set_config(const struct device *dev, struct net_if *iface,
			    enum ethernet_config_type type, const struct ethernet_config *config)
{
	struct dayna_data *d = dev->data;

	ARG_UNUSED(iface);

	if (type == ETHERNET_CONFIG_TYPE_FILTER) {
		if (!config->filter.set) {
			return 0; /* BlueSCSI has no "remove multicast" command */
		}
		if (!d->present) {
			return -ENODEV;
		}
		return dayna_add_multicast(dev, config->filter.mac_address.addr);
	}
	return -ENOTSUP;
}

#if defined(CONFIG_NET_STATISTICS_ETHERNET)
static struct net_stats_eth *dayna_get_stats(const struct device *dev, struct net_if *iface)
{
	struct dayna_data *d = dev->data;

	ARG_UNUSED(iface);
	d->stats.bytes.received = d->cnt.rx_bytes;
	d->stats.bytes.sent = d->cnt.tx_bytes;
	d->stats.pkts.rx = d->cnt.rx_packets;
	d->stats.pkts.tx = d->cnt.tx_packets;
	d->stats.errors.rx = d->cnt.rx_errors + d->cnt.rx_frame_errors + d->cnt.rx_crc_errors;
	d->stats.errors.tx = d->cnt.tx_errors;
	d->stats.error_details.rx_frame_errors = d->cnt.rx_frame_errors;
	d->stats.error_details.rx_crc_errors = d->cnt.rx_crc_errors;
	d->stats.error_details.rx_no_buffer_count = d->cnt.rx_dropped;
	return &d->stats;
}
#endif

static void dayna_iface_init(struct net_if *iface)
{
	const struct device *dev = net_if_get_device(iface);
	struct dayna_data *d = dev->data;

	d->iface = iface;
	(void)net_if_set_link_addr(iface, d->mac, 6, NET_LINK_ETHERNET);
	ethernet_init(iface);
	net_if_carrier_off(iface);
	d->carrier = false;

	k_thread_create(&d->thread, d->stack, K_KERNEL_STACK_SIZEOF(d->stack), dayna_rx_thread,
			(void *)dev, NULL, NULL, K_PRIO_PREEMPT(CONFIG_ETH_DAYNAPORT_RX_PRIO), 0,
			K_NO_WAIT);
	k_thread_name_set(&d->thread, "dayna_rx");
}

static const struct ethernet_api dayna_api = {
	.iface_api.init = dayna_iface_init,
	.get_capabilities = dayna_caps,
	.set_config = dayna_set_config,
#if defined(CONFIG_NET_STATISTICS_ETHERNET)
	.get_stats = dayna_get_stats,
#endif
	.send = dayna_send,
};

static int dayna_init(const struct device *dev)
{
	const struct dayna_config *cfg = dev->config;
	struct dayna_data *d = dev->data;

	d->dev = dev;
	k_sem_init(&d->kick, 0, 1);
	d->id = cfg->id_cfg == DAYNA_PROBE_ID ? 0 : cfg->id_cfg;

	if (!device_is_ready(cfg->host)) {
		LOG_ERR("SCSI host not ready");
		return -ENODEV;
	}
	/*
	 * Probe synchronously so the interface comes up with the device's MAC.
	 * Costs one selection timeout (250 ms) per absent ID; if nothing is
	 * found the RX thread keeps retrying and fixes the MAC up later.
	 */
	if (dayna_probe(dev) < 0) {
		LOG_WRN("no DaynaPORT found (yet)");
		if (cfg->has_local_mac && mac_valid(cfg->local_mac)) {
			memcpy(d->mac, cfg->local_mac, 6);
		} else {
			sys_rand_get(d->mac, 6);
			d->mac[0] = (d->mac[0] & 0xfe) | 0x02;
		}
	}
	d->last_traffic = k_uptime_get() - DAYNA_COOL_MS;
	return 0;
}

#define DAYNA_LOCAL_MAC(inst)                                                                   \
	COND_CODE_1(DT_INST_NODE_HAS_PROP(inst, local_mac_address),                              \
		    (DT_INST_PROP(inst, local_mac_address)), ({0}))

#define DAYNA_DEFINE(inst)                                                                      \
	BUILD_ASSERT(DT_INST_REG_ADDR(inst) <= 7 || DT_INST_REG_ADDR(inst) == DAYNA_PROBE_ID,    \
		     "dayna,scsi-link reg must be a SCSI ID or 0xff");                           \
	static const struct dayna_config dayna_cfg_##inst = {                                   \
		.host = DEVICE_DT_GET(DT_INST_BUS(inst)),                                       \
		.id_cfg = DT_INST_REG_ADDR(inst),                                               \
		.skip_ids = DT_INST_PROP(inst, skip_ids),                                       \
		.poll_active_ms = DT_INST_PROP(inst, poll_active_ms),                           \
		.poll_idle_ms = DT_INST_PROP(inst, poll_idle_ms),                               \
		.has_local_mac = DT_INST_NODE_HAS_PROP(inst, local_mac_address),                \
		.local_mac = DAYNA_LOCAL_MAC(inst),                                             \
	};                                                                                      \
	static struct dayna_data dayna_data_##inst;                                             \
	ETH_NET_DEVICE_DT_INST_DEFINE(inst, dayna_init, NULL, &dayna_data_##inst,               \
				      &dayna_cfg_##inst, CONFIG_ETH_INIT_PRIORITY, &dayna_api,  \
				      NET_ETH_MTU);

DT_INST_FOREACH_STATUS_OKAY(DAYNA_DEFINE)
