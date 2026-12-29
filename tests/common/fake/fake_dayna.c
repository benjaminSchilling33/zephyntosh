/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Test model of the BlueSCSI v2 DaynaPORT emulation, firmware tag
 * v2026.08.17 (commit 4d0f96fe), re-implemented from
 * lib/SCSI2SD/src/firmware/network.c / network.h (ISC licence; behaviour
 * only, no code copied). Line references are to that tag.
 *
 * Gaps: 75 us after each packet header and 300 us between packets are
 * modelled as delays of FAKE_GAP_HDR / FAKE_GAP_PKT register accesses.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/sys/byteorder.h>
#include <mac/scsi.h>
#include "fake_scsi.h"

#define FAKE_GAP_HDR 40
#define FAKE_GAP_PKT 120
#define DAYNA_SCSI_PACKET_MAX 1524 /* network.h:34 */

/* sense keys */
#define SK_ILLEGAL_REQUEST 0x05

enum { W_HDR, W_DATA, W_SINGLE, W_JOIN, W_BUF };

uint32_t fake_crc32(const void *buf, size_t size)
{
	/* bitwise reflected CRC-32 (poly 0xEDB88320), same result as network.c:78-89 */
	const uint8_t *p = buf;
	uint32_t crc = ~0U;

	while (size--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
		}
	}
	return ~crc;
}

/* scsiNetworkEnqueue, network.c:482-520 */
int fake_dayna_enqueue(struct fake_dayna *d, const uint8_t *buf, size_t len)
{
	unsigned int key;
	uint8_t *p;
	uint32_t crc;

	if (!d->enabled) {
		return 0;
	}
	if (len + 4 > FAKE_DAYNA_PKTMAX) {
		return 0;
	}
	key = irq_lock();
	p = d->packets[d->write_index];
	memcpy(p, buf, len);
	if (len < 60) {
		memset(p + len, 0, 60 - len);
		len = 60;
	}
	crc = fake_crc32(p, len);
	p[len] = crc & 0xff;
	p[len + 1] = (crc >> 8) & 0xff;
	p[len + 2] = (crc >> 16) & 0xff;
	p[len + 3] = (crc >> 24) & 0xff;
	d->sizes[d->write_index] = len + 4;
	d->write_index = (d->write_index == FAKE_DAYNA_QUEUE - 1) ? 0 : d->write_index + 1;
	/* if write catches read, the whole ring looks empty (network.c:514-517) */
	irq_unlock(key);
	return 1;
}

int fake_dayna_queued(struct fake_dayna *d)
{
	int n = (int)d->write_index - (int)d->read_index;

	return n < 0 ? n + FAKE_DAYNA_QUEUE : n;
}

static void sense(struct fake_dayna *d)
{
	ARG_UNUSED(d);
}

/* READ(6), network.c:224-336 */
static void dayna_read(struct fake_dayna *d, const uint8_t *cdb, uint32_t size)
{
	struct fake_target *t = &d->t;
	int multi = (cdb[5] & 0x40) != 0;
	size_t out = 0;
	int done, total;

	d->reads++;
	d->last_read_cdb5 = cdb[5];
	d->last_read_size = size;
	d->last_read_npkts = 0;

	if (size == 1) {
		fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
		return;
	}
	if (d->read_index == d->write_index) {
		static const uint8_t zero[6];

		fake_tgt_data_in(t, zero, 6, SCSI_STATUS_GOOD);
		return;
	}

	for (done = 0, total = 0; !done;) {
		int idx = d->read_index;
		int len = d->sizes[idx];

		total += len + 6;
		d->read_index = (d->read_index == FAKE_DAYNA_QUEUE - 1) ? 0 : d->read_index + 1;
		done = (d->read_index == d->write_index);
		if (!done && !multi) {
			done = 1;
		}
		if (!done && (uint32_t)(total + DAYNA_SCSI_PACKET_MAX + 6) > size) {
			done = 1;
		}
		if (!done && total >= (DAYNA_SCSI_PACKET_MAX + 6) * 2) {
			done = 1;
		}

		if (out + 6 + len > sizeof(t->din)) {
			break; /* model limit, never hit with the firmware's caps */
		}
		if (out > 0) {
			fake_tgt_gap(t, out, FAKE_GAP_PKT);
		}
		t->din[out + 0] = (len >> 8) & 0xff;
		t->din[out + 1] = len & 0xff;
		t->din[out + 2] = 0;
		t->din[out + 3] = 0;
		t->din[out + 4] = 0;
		t->din[out + 5] = done ? 0 : 0x10;
		out += 6;
		fake_tgt_gap(t, out, FAKE_GAP_HDR);
		memcpy(&t->din[out], d->packets[idx], len);
		out += len;
		d->last_read_npkts++;
	}
	t->din_len = out;
	t->status = SCSI_STATUS_GOOD;
}

static void wifi_entry(uint8_t *p, const struct fake_wifi_net *n)
{
	memset(p, 0, 74);
	for (int i = 0; i < 64 && n->ssid[i]; i++) {
		p[i] = (uint8_t)n->ssid[i];
	}
	memcpy(p + 64, n->bssid, 6);
	p[70] = (uint8_t)n->rssi;
	p[71] = n->channel;
	p[72] = n->flags;
}

static void dayna_wifi(struct fake_dayna *d, const uint8_t *cdb, uint32_t size)
{
	struct fake_target *t = &d->t;
	uint8_t buf[2 + 74 * 10];

	switch (cdb[1]) {
	case 0x01: /* SCAN, network.c:91-98 */
		d->scan_running = true;
		d->scan_polls_left = 2;
		buf[0] = 1;
		fake_tgt_data_in(t, buf, 1, SCSI_STATUS_GOOD);
		break;
	case 0x02: /* COMPLETE, network.c:100-106 */
		if (d->scan_running && d->scan_polls_left > 0) {
			d->scan_polls_left--;
		} else {
			d->scan_running = false;
		}
		buf[0] = d->scan_running ? 0 : 1;
		fake_tgt_data_in(t, buf, 1, SCSI_STATUS_GOOD);
		break;
	case 0x03: { /* SCAN_RESULTS, network.c:108-164 */
		size_t netsize;

		if (d->scan_running || size < 2) {
			fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
			break;
		}
		netsize = 74 * d->nnets;
		if (netsize + 2 > size) {
			netsize = size - 2;
			netsize -= netsize % 74;
		}
		buf[0] = (netsize >> 8) & 0xff;
		buf[1] = netsize & 0xff;
		for (size_t i = 0; i < netsize / 74; i++) {
			wifi_entry(&buf[2 + 74 * i], &d->nets[i]);
		}
		fake_tgt_data_in(t, buf, netsize + 2, SCSI_STATUS_GOOD);
		break;
	}
	case 0x04: /* INFO, network.c:166-189: always 2 + 74 bytes */
		buf[0] = 0;
		buf[1] = 74;
		wifi_entry(&buf[2], &d->cur);
		fake_tgt_data_in(t, buf, 76, SCSI_STATUS_GOOD);
		break;
	case 0x05: /* JOIN, network.c:191-212 */
		if (size != 130) {
			fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
			break;
		}
		d->wstate = W_JOIN;
		d->wpos = 0;
		fake_tgt_data_out(t, SCSI_STATUS_GOOD);
		break;
	default:
		/* unknown sub-command: falls out of the switch, status GOOD (network.c:459-476) */
		fake_tgt_status(t, SCSI_STATUS_GOOD);
		break;
	}
}

static void dayna_command(struct fake_target *t, const uint8_t *cdb, int len)
{
	struct fake_dayna *d = CONTAINER_OF(t, struct fake_dayna, t);
	uint32_t size = ((uint32_t)cdb[3] << 8) + cdb[4];

	ARG_UNUSED(len);

	switch (cdb[0]) {
	case SCSI_OP_INQUIRY: {
		uint8_t inq[36] = {0x03, 0x00, 0x01, 0x01, 0x1f, 0, 0, 0x18};
		size_t n = cdb[4] ? cdb[4] : 256;

		memcpy(&inq[8], "Dayna   ", 8);
		memcpy(&inq[16], "SCSI/Link       ", 16);
		memcpy(&inq[32], "2.0f", 4);
		fake_tgt_data_in(t, inq, MIN(n, sizeof(inq)), SCSI_STATUS_GOOD);
		break;
	}
	case SCSI_OP_REQUEST_SENSE: {
		uint8_t s[18] = {0x70, 0, 0, 0, 0, 0, 0, 10};

		fake_tgt_data_in(t, s, MIN((size_t)(cdb[4] ? cdb[4] : 4), sizeof(s)),
				 SCSI_STATUS_GOOD);
		break;
	}
	case SCSI_OP_TEST_UNIT_READY:
		fake_tgt_status(t, SCSI_STATUS_GOOD);
		break;
	case 0x08:
		dayna_read(d, cdb, size);
		break;
	case 0x09: { /* network.c:338-347: 18 bytes regardless of alloc */
		uint8_t m[18] = {0};

		memcpy(m, d->mac, 6);
		fake_tgt_data_in(t, m, 18, SCSI_STATUS_GOOD);
		break;
	}
	case 0x0a: /* network.c:349-402 */
		d->wsingle = (cdb[5] == 0);
		d->wpos = 0;
		if (d->wsingle) {
			d->wlen = MIN(size, (uint32_t)FAKE_DAYNA_PKTMAX);
			d->wstate = W_SINGLE;
			d->tx_single++;
		} else {
			d->wstate = W_HDR;
			d->tx_framed++;
		}
		fake_tgt_data_out(t, SCSI_STATUS_GOOD);
		break;
	case 0x0c:
	case 0x1a:
	case 0x80:
		fake_tgt_status(t, SCSI_STATUS_GOOD);
		break;
	case 0x0d: /* network.c:409-424 */
	case 0x40:
		memcpy(d->dout_cmd, cdb, 6);
		d->dout_len = cdb[0] == 0x40 ? 6 : MIN(size, (uint32_t)sizeof(d->dout_buf));
		d->dout_pos = 0;
		d->wstate = W_BUF;
		if (d->dout_len == 0) {
			fake_tgt_status(t, SCSI_STATUS_GOOD);
		} else {
			fake_tgt_data_out(t, SCSI_STATUS_GOOD);
		}
		break;
	case 0x0e: /* network.c:426-439 */
		if (cdb[5] & 0x80) {
			d->enabled = true;
			d->read_index = d->write_index = 0;
		} else {
			d->enabled = false;
		}
		fake_tgt_status(t, SCSI_STATUS_GOOD);
		break;
	case 0x1c:
		if (d->no_wifi_cmds) {
			/* older firmware: RECEIVE DIAGNOSTIC fallback; model as CHECK */
			fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
		} else {
			dayna_wifi(d, cdb, size);
		}
		break;
	default:
		sense(d);
		fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
		break;
	}
}

static void frame_out(struct fake_dayna *d, const uint8_t *f, size_t len)
{
	d->tx_frames++;
	memcpy(d->last_tx, f, len);
	d->last_tx_len = len;
	if (d->tx_cb != NULL) {
		d->tx_cb(f, len, d->tx_user);
	}
}

static bool dayna_data_out(struct fake_target *t, uint8_t b)
{
	struct fake_dayna *d = CONTAINER_OF(t, struct fake_dayna, t);

	switch (d->wstate) {
	case W_SINGLE:
		d->wbuf[d->wpos++] = b;
		if (d->wpos >= d->wlen) {
			frame_out(d, d->wbuf, d->wlen);
			return false;
		}
		return true;
	case W_HDR:
		d->whdr[d->wpos++] = b;
		if (d->wpos < 4) {
			return true;
		}
		d->wlen = sys_get_be16(d->whdr);
		d->wpos = 0;
		if (d->wlen == 0) {
			return false; /* final header (network.c:371-376) */
		}
		if (d->wlen > FAKE_DAYNA_PKTMAX) {
			d->wlen = FAKE_DAYNA_PKTMAX;
		}
		d->wstate = W_DATA;
		return true;
	case W_DATA:
		d->wbuf[d->wpos++] = b;
		if (d->wpos >= d->wlen) {
			frame_out(d, d->wbuf, d->wlen);
			d->wstate = W_HDR;
			d->wpos = 0;
		}
		return true;
	case W_JOIN:
		d->join_buf[d->wpos++] = b;
		if (d->wpos < 130) {
			return true;
		}
		memcpy(d->joined_ssid, d->join_buf, 64);
		d->joined_ssid[63] = 0;
		memcpy(d->joined_key, d->join_buf + 64, 64);
		d->joined_key[63] = 0;
		d->joined_channel = d->join_buf[128];
		d->joins++;
		/* pretend the association succeeds immediately */
		memset(&d->cur, 0, sizeof(d->cur));
		strncpy(d->cur.ssid, d->joined_ssid, sizeof(d->cur.ssid) - 1);
		d->cur.rssi = -50;
		d->cur.channel = d->joined_channel ? d->joined_channel : 6;
		return false;
	case W_BUF:
		d->dout_buf[d->dout_pos++] = b;
		if (d->dout_pos < d->dout_len) {
			return true;
		}
		if (d->dout_cmd[0] == 0x0d && d->nmcast < 8) {
			memcpy(d->mcast[d->nmcast++], d->dout_buf, 6);
		}
		return false;
	default:
		return false;
	}
}

static void dayna_bus_reset(struct fake_target *t)
{
	struct fake_dayna *d = CONTAINER_OF(t, struct fake_dayna, t);

	/* conservative: assume a reset disables the interface */
	d->enabled = false;
}

static const struct fake_target_ops dayna_ops = {
	.command = dayna_command,
	.data_out = dayna_data_out,
	.bus_reset = dayna_bus_reset,
};

void fake_dayna_init(struct fake_dayna *d, uint8_t id, const uint8_t mac[6])
{
	memset(d, 0, sizeof(*d));
	d->t.ops = &dayna_ops;
	memcpy(d->mac, mac, 6);
	fake_bus_attach(&d->t, id);
}

/* ---------------------------------------------------------------------- */
/* Disk                                                                    */

static void disk_command(struct fake_target *t, const uint8_t *cdb, int len)
{
	struct fake_disk *d = CONTAINER_OF(t, struct fake_disk, t);

	ARG_UNUSED(len);

	if (cdb[0] == SCSI_OP_INQUIRY) {
		uint8_t inq[36] = {0x00, 0x00, 0x02, 0x02, 0x1f, 0, 0, 0x18};

		memcpy(&inq[8], "BlueSCSI", 8);
		memcpy(&inq[16], "HARDDRIVE       ", 16);
		memcpy(&inq[32], "2.0 ", 4);
		fake_tgt_data_in(t, inq, MIN((size_t)cdb[4], sizeof(inq)), SCSI_STATUS_GOOD);
		return;
	}
	if (cdb[0] == SCSI_OP_REQUEST_SENSE) {
		uint8_t s[18] = {0x70, 0, d->sense_key, 0, 0, 0, 0, 10};

		d->sense_key = 0;
		fake_tgt_data_in(t, s, MIN((size_t)cdb[4], sizeof(s)), SCSI_STATUS_GOOD);
		return;
	}
	if (d->unit_attention) {
		d->unit_attention = false;
		d->sense_key = 0x06;
		fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
		return;
	}
	switch (cdb[0]) {
	case SCSI_OP_TEST_UNIT_READY:
		fake_tgt_status(t, SCSI_STATUS_GOOD);
		break;
	case 0x08: { /* READ(6): block n filled with (lba + i) */
		uint32_t lba = ((cdb[1] & 0x1f) << 16) | (cdb[2] << 8) | cdb[3];
		uint32_t n = cdb[4] ? cdb[4] : 256;
		uint8_t *p = t->din;

		if (n * 512 > sizeof(t->din)) {
			n = sizeof(t->din) / 512;
		}
		for (uint32_t i = 0; i < n * 512; i++) {
			p[i] = (uint8_t)(lba + i);
		}
		t->din_len = n * 512;
		t->status = SCSI_STATUS_GOOD;
		break;
	}
	default:
		d->sense_key = SK_ILLEGAL_REQUEST;
		fake_tgt_status(t, SCSI_STATUS_CHECK_CONDITION);
		break;
	}
}

static bool disk_data_out(struct fake_target *t, uint8_t b)
{
	ARG_UNUSED(t);
	ARG_UNUSED(b);
	return false;
}

static const struct fake_target_ops disk_ops = {
	.command = disk_command,
	.data_out = disk_data_out,
};

void fake_disk_init(struct fake_disk *d, uint8_t id)
{
	memset(d, 0, sizeof(*d));
	d->t.ops = &disk_ops;
	fake_bus_attach(&d->t, id);
}
