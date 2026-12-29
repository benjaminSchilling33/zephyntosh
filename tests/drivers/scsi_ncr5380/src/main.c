/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * NCR 5380 host layer against the register/bus/target model.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <mac/scsi.h>
#include "fake_scsi.h"

#define SCSI_NODE DT_NODELABEL(scsi)
#define DISK_ID   0
#define DAYNA_ID  4
#define EMPTY_ID  3

static const struct device *const host = DEVICE_DT_GET(SCSI_NODE);
static struct fake_disk disk;
static struct fake_dayna dayna;
static const uint8_t dayna_mac[6] = {0x00, 0x80, 0x19, 0xc0, 0xff, 0xee};

static int fake_setup(void)
{
	fake_bus_init(DT_REG_ADDR_BY_IDX(SCSI_NODE, 0), DT_REG_ADDR_BY_IDX(SCSI_NODE, 1), 4, 1,
		      0x60, 0x01);
	fake_disk_init(&disk, DISK_ID);
	fake_dayna_init(&dayna, DAYNA_ID, dayna_mac);
	return 0;
}
SYS_INIT(fake_setup, PRE_KERNEL_1, 0);

static struct scsi_host_stats before;

static void *suite_setup(void)
{
	zassert_true(device_is_ready(host));
	return NULL;
}

static void before_each(void *f)
{
	ARG_UNUSED(f);
	fake_bus_clear_stats();
	before = *scsi_host_get_stats(host);
}

static void after_each(void *f)
{
	struct fake_bus_stats *s = fake_bus_get_stats();

	ARG_UNUSED(f);
	zassert_equal(s->bad_access, 0, "access outside the Mac register map");
	zassert_equal(s->conflicts, 0, "data bus driven by both sides");
	zassert_equal(s->undriven, 0, "target latched an undriven byte");
	zassert_equal(s->dack_errors, 0, "DACK access without DRQ (would bus-error)");
	zassert_true(fake_bus_idle(), "bus left busy");
}

ZTEST_SUITE(ncr5380, NULL, suite_setup, before_each, after_each, NULL);

ZTEST(ncr5380, test_inquiry_disk)
{
	struct scsi_inquiry_data inq;

	zassert_ok(scsi_inquiry(host, DISK_ID, &inq));
	zassert_equal(inq.peripheral & 0x1f, 0x00);
	zassert_str_equal(inq.vendor, "BlueSCSI");
	zassert_str_equal(inq.product, "HARDDRIVE");
	zassert_equal(disk.t.last_cdb_len, 6);
	zassert_equal(disk.t.last_cdb[0], 0x12);
	zassert_equal(disk.t.last_cdb[4], 36);
}

ZTEST(ncr5380, test_inquiry_dayna)
{
	struct scsi_inquiry_data inq;

	zassert_ok(scsi_inquiry(host, DAYNA_ID, &inq));
	zassert_equal(inq.peripheral, 0x03, "processor device");
	zassert_str_equal(inq.vendor, "Dayna");
	zassert_str_equal(inq.product, "SCSI/Link");
	zassert_str_equal(inq.revision, "2.0f");
}

ZTEST(ncr5380, test_selection_timeout)
{
	struct scsi_inquiry_data inq;
	const struct scsi_host_stats *s;

	zassert_equal(scsi_inquiry(host, EMPTY_ID, &inq), -ENODEV);
	s = scsi_host_get_stats(host);
	zassert_equal(s->sel_timeouts, before.sel_timeouts + 1);
	zassert_equal(s->bus_resets, before.bus_resets, "no reset for an empty ID");
}

ZTEST(ncr5380, test_invalid_target)
{
	uint8_t cdb[6] = {0};
	struct scsi_xfer x = {.target = 7, .cdb = cdb, .cdb_len = 6};

	zassert_equal(scsi_transfer(host, &x), -EINVAL, "host ID");
	x.target = 8;
	zassert_equal(scsi_transfer(host, &x), -EINVAL);
}

ZTEST(ncr5380, test_slow_selection)
{
	int ret;

	disk.t.sel_delay = 300; /* register accesses, well inside 250 ms */
	ret = scsi_test_unit_ready(host, DISK_ID);
	disk.t.sel_delay = 0;
	zassert_ok(ret);
}

ZTEST(ncr5380, test_check_condition_sense)
{
	uint8_t cdb[6] = {SCSI_OP_TEST_UNIT_READY};
	uint8_t sense[18];
	struct scsi_xfer x = {
		.target = DISK_ID,
		.cdb = cdb,
		.cdb_len = 6,
		.sense = sense,
		.sense_len = sizeof(sense),
	};

	disk.unit_attention = true;
	zassert_ok(scsi_transfer(host, &x));
	zassert_equal(x.status, SCSI_STATUS_CHECK_CONDITION);
	zassert_true(x.sense_valid);
	zassert_equal(sense[0], 0x70);
	zassert_equal(sense[2] & 0x0f, 0x06, "unit attention");
	zassert_equal(scsi_host_get_stats(host)->check_conditions, before.check_conditions + 1);
	/* condition cleared */
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

ZTEST(ncr5380, test_bad_status_simple_cmd)
{
	uint8_t cdb[6] = {0xc7, 0, 0, 0, 0, 0}; /* unsupported */

	zassert_equal(scsi_simple_cmd(host, DISK_ID, cdb, 6, SCSI_DIR_NONE, NULL, 0, NULL), -EIO);
}

ZTEST(ncr5380, test_overrun_drained)
{
	/* 0x09 always returns 18 bytes (network.c:338-347); ask for 6 */
	uint8_t cdb[6] = {0x09, 0, 0, 0, 6, 0};
	uint8_t mac[6];
	struct scsi_xfer x = {
		.target = DAYNA_ID, .cdb = cdb, .cdb_len = 6,
		.buf = mac, .len = sizeof(mac), .mode = SCSI_XFER_AUTO,
	};

	zassert_ok(scsi_transfer(host, &x));
	zassert_equal(x.status, SCSI_STATUS_GOOD);
	zassert_equal(x.moved, 6);
	zassert_equal(x.overrun, 12);
	zassert_mem_equal(mac, dayna_mac, 6);
}

ZTEST(ncr5380, test_underrun)
{
	uint8_t cdb[6] = {SCSI_OP_INQUIRY, 0, 0, 0, 255, 0};
	uint8_t buf[255];
	struct scsi_xfer x = {
		.target = DISK_ID, .cdb = cdb, .cdb_len = 6,
		.buf = buf, .len = sizeof(buf), .mode = SCSI_XFER_AUTO,
	};

	zassert_ok(scsi_transfer(host, &x));
	zassert_equal(x.moved, 36);
	zassert_equal(x.overrun, 0);
}

static void check_blocks(const uint8_t *buf, uint32_t lba, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		zassert_equal(buf[i], (uint8_t)(lba + i), "byte %u", (unsigned int)i);
	}
}

static void read_blocks(enum scsi_xfer_mode mode)
{
	static uint8_t buf[4 * 512];
	uint8_t cdb[6] = {0x08, 0x00, 0x00, 0x05, 4, 0};
	struct scsi_xfer x = {
		.target = DISK_ID, .cdb = cdb, .cdb_len = 6,
		.buf = buf, .len = sizeof(buf), .mode = mode,
	};

	memset(buf, 0xaa, sizeof(buf));
	zassert_ok(scsi_transfer(host, &x));
	zassert_equal(x.status, SCSI_STATUS_GOOD);
	zassert_equal(x.moved, sizeof(buf));
	check_blocks(buf, 5, sizeof(buf));
}

ZTEST(ncr5380, test_read_blocks_pio)
{
	read_blocks(SCSI_XFER_PIO);
	zassert_equal(fake_bus_get_stats()->dack_reads, 0);
}

ZTEST(ncr5380, test_read_blocks_auto)
{
	read_blocks(SCSI_XFER_AUTO);
	if (IS_ENABLED(CONFIG_SCSI_NCR5380_PDMA)) {
		/* all but the last byte of the data phase by pseudo-DMA; the last
		 * one goes by PIO so the handshake ends cleanly (ncr_move_in)
		 */
		zassert_equal(fake_bus_get_stats()->dack_reads, 2047, "pseudo-DMA used");
	} else {
		zassert_equal(fake_bus_get_stats()->dack_reads, 0);
	}
}

ZTEST(ncr5380, test_read_blocks_blind)
{
	read_blocks(SCSI_XFER_BLIND);
}

ZTEST(ncr5380, test_unexpected_bus_free)
{
	static uint8_t buf[2048];
	uint8_t cdb[6] = {0x08, 0, 0, 0, 4, 0};
	struct scsi_xfer x = {
		.target = DISK_ID, .cdb = cdb, .cdb_len = 6,
		.buf = buf, .len = sizeof(buf), .mode = SCSI_XFER_AUTO,
	};

	disk.t.drop_bsy_after = 100;
	zassert_equal(scsi_transfer(host, &x), -EIO);
	zassert_equal(scsi_host_get_stats(host)->phase_errors, before.phase_errors + 1);
	/* bus is usable again */
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

ZTEST(ncr5380, test_req_timeout_resets_bus)
{
	static uint8_t buf[512];
	uint8_t cdb[6] = {0x08, 0, 0, 0, 1, 0};
	struct scsi_xfer x = {
		.target = DISK_ID, .cdb = cdb, .cdb_len = 6,
		.buf = buf, .len = sizeof(buf), .mode = SCSI_XFER_AUTO, .timeout_ms = 20,
	};
	uint32_t resets_seen = disk.t.resets_seen;

	disk.t.hang_in_data = true;
	zassert_equal(scsi_transfer(host, &x), -ETIMEDOUT);
	zassert_equal(scsi_host_get_stats(host)->bus_resets, before.bus_resets + 1);
	zassert_equal(disk.t.resets_seen, resets_seen + 1, "RST reached the targets");
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

ZTEST(ncr5380, test_arbitration_lost_retries)
{
	fake_bus_lose_arbitration(3);
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
	zassert_equal(scsi_host_get_stats(host)->arb_lost, before.arb_lost + 3);
}

ZTEST(ncr5380, test_stuck_bus_reset)
{
	fake_bus_stuck_bsy(true);
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
	zassert_equal(scsi_host_get_stats(host)->bus_resets, before.bus_resets + 1);
}

ZTEST(ncr5380, test_target_wants_longer_cdb)
{
	disk.t.want_long_cdb = true;
	zassert_equal(scsi_test_unit_ready(host, DISK_ID), -EIO);
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

ZTEST(ncr5380, test_reserved_phase)
{
	disk.t.bad_phase = 4;
	zassert_equal(scsi_test_unit_ready(host, DISK_ID), -EIO);
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

ZTEST(ncr5380, test_bus_reset_api)
{
	uint32_t seen = disk.t.resets_seen;

	zassert_ok(scsi_bus_reset(host));
	zassert_equal(disk.t.resets_seen, seen + 1);
	zassert_ok(scsi_test_unit_ready(host, DISK_ID));
}

/*
 * Data-phase callback: variable-length framed DATA IN, the way the
 * DaynaPORT driver reads packets.
 */
struct frame_ctx {
	int frames;
	uint16_t lens[8];
	uint8_t flags[8];
	uint8_t last[64];
};

static int frame_cb(const struct device *h, struct scsi_xfer *x, int phase)
{
	struct frame_ctx *c = x->user;

	zassert_equal(phase, SCSI_PHASE_DATA_IN);
	for (;;) {
		uint8_t hdr[6];
		uint16_t len;
		int r = scsi_data_in(h, hdr, 6, SCSI_XFER_PIO);

		if (r < 6) {
			return r < 0 ? r : 0;
		}
		len = sys_get_be16(hdr);
		if (len == 0) {
			return 0;
		}
		c->lens[c->frames] = len;
		c->flags[c->frames] = hdr[5];
		r = scsi_data_in(h, c->last, MIN(len, sizeof(c->last)), SCSI_XFER_AUTO);
		zassert_equal(r, MIN(len, sizeof(c->last)));
		if (len > sizeof(c->last)) {
			r = scsi_data_in(h, NULL, len - sizeof(c->last), SCSI_XFER_AUTO);
			zassert_equal(r, len - sizeof(c->last));
		}
		c->frames++;
		r = scsi_wait_phase(h, 100000);
		if (r != SCSI_PHASE_DATA_IN) {
			return 0;
		}
	}
}

ZTEST(ncr5380, test_data_phase_callback_multi_packet)
{
	uint8_t f[100];
	uint8_t en[6] = {0x0e, 0, 0, 0, 0, 0x80};
	uint8_t rd[6] = {0x08, 0, 0, 0x0c, 0x00, 0xc0};
	struct frame_ctx c = {0};
	struct scsi_xfer x = {
		.target = DAYNA_ID, .cdb = rd, .cdb_len = 6,
		.data_phase = frame_cb, .user = &c,
	};

	zassert_ok(scsi_simple_cmd(host, DAYNA_ID, en, 6, SCSI_DIR_NONE, NULL, 0, NULL));
	for (int i = 0; i < 3; i++) {
		memset(f, 0x10 + i, sizeof(f));
		zassert_equal(fake_dayna_enqueue(&dayna, f, 20 + 30 * i), 1);
	}
	zassert_ok(scsi_transfer(host, &x));
	zassert_equal(x.status, SCSI_STATUS_GOOD);
	zassert_equal(c.frames, 3);
	zassert_equal(c.lens[0], 64, "padded to 60 + CRC");
	zassert_equal(c.lens[1], 64);
	zassert_equal(c.lens[2], 84);
	zassert_equal(c.flags[0], 0x10);
	zassert_equal(c.flags[1], 0x10);
	zassert_equal(c.flags[2], 0x00);
}
