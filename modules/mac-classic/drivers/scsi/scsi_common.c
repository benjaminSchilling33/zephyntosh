/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host-independent SCSI helpers.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <mac/scsi.h>

int scsi_simple_cmd(const struct device *host, uint8_t target, const uint8_t *cdb,
		    uint8_t cdb_len, enum scsi_dir dir, void *buf, size_t len, size_t *moved)
{
	uint8_t sense[SCSI_SENSE_LEN];
	struct scsi_xfer x = {
		.target = target,
		.cdb = cdb,
		.cdb_len = cdb_len,
		.dir = dir,
		.buf = buf,
		.len = len,
		.mode = SCSI_XFER_AUTO,
		.sense = sense,
		.sense_len = sizeof(sense),
	};
	int ret = scsi_transfer(host, &x);

	if (moved != NULL) {
		*moved = x.moved;
	}
	if (ret < 0) {
		return ret;
	}
	return x.status == SCSI_STATUS_GOOD ? 0 : -EIO;
}

static void copy_field(char *dst, const uint8_t *src, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		uint8_t c = src[i];

		dst[i] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
	}
	dst[n] = '\0';
	while (n > 0 && dst[n - 1] == ' ') {
		dst[--n] = '\0';
	}
}

void scsi_inquiry_parse(const uint8_t *raw, size_t len, struct scsi_inquiry_data *out)
{
	uint8_t tmp[SCSI_INQUIRY_LEN] = {0};

	memcpy(tmp, raw, MIN(len, sizeof(tmp)));
	out->peripheral = tmp[0];
	out->version = tmp[2];
	copy_field(out->vendor, &tmp[8], 8);
	copy_field(out->product, &tmp[16], 16);
	copy_field(out->revision, &tmp[32], 4);
}

int scsi_inquiry(const struct device *host, uint8_t target, struct scsi_inquiry_data *out)
{
	uint8_t cdb[6] = {SCSI_OP_INQUIRY, 0, 0, 0, SCSI_INQUIRY_LEN, 0};
	uint8_t raw[SCSI_INQUIRY_LEN] = {0};
	size_t moved = 0;
	int ret;

	ret = scsi_simple_cmd(host, target, cdb, sizeof(cdb), SCSI_DIR_IN, raw, sizeof(raw),
			      &moved);
	if (ret < 0) {
		return ret;
	}
	if (moved < 5) {
		return -EIO;
	}
	scsi_inquiry_parse(raw, moved, out);
	return 0;
}

int scsi_request_sense(const struct device *host, uint8_t target, uint8_t *sense, uint8_t len)
{
	uint8_t cdb[6] = {SCSI_OP_REQUEST_SENSE, 0, 0, 0, len, 0};
	struct scsi_xfer x = {
		.target = target,
		.cdb = cdb,
		.cdb_len = 6,
		.dir = SCSI_DIR_IN,
		.buf = sense,
		.len = len,
		.mode = SCSI_XFER_PIO,
	};
	int ret = scsi_transfer(host, &x);

	if (ret < 0) {
		return ret;
	}
	return x.status == SCSI_STATUS_GOOD ? 0 : -EIO;
}

int scsi_test_unit_ready(const struct device *host, uint8_t target)
{
	uint8_t cdb[6] = {SCSI_OP_TEST_UNIT_READY, 0, 0, 0, 0, 0};

	return scsi_simple_cmd(host, target, cdb, 6, SCSI_DIR_NONE, NULL, 0, NULL);
}
