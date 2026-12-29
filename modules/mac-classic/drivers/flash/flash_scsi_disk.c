/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Flash API on a SCSI direct-access disk (the ZBoot boot disk on the
 * BlueSCSI). Flash offset = byte offset on the disk; erase writes 0xff.
 * READ(10)/WRITE(10) through the SCSI host (include/mac/scsi.h), at most
 * 32 KiB per command, partial blocks by read-modify-write.
 *
 * With slot0_partition and slot1_partition (equal size) on this device the
 * two disk areas can be swapped (scsi_disk_flash_set_swap()), see
 * include/mac/scsi_disk_flash.h.
 */

#define DT_DRV_COMPAT zom_scsi_disk_flash

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include <mac/scsi.h>
#include <mac/scsi_disk_flash.h>
#ifdef CONFIG_MAC68K_BOOTINFO
#include <mac/bootinfo.h>
#endif

LOG_MODULE_REGISTER(flash_scsi_disk, CONFIG_FLASH_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "one boot disk supported");

#define BLK             SCSI_DISK_FLASH_BLOCK
#define MAX_XFER_BLOCKS 64U   /* 32 KiB per READ(10)/WRITE(10) */
#define RW_TIMEOUT_MS   5000U /* per phase; SD card writes can stall */

#define DISK_NODE  DT_DRV_INST(0)
#define DISK_SIZE  DT_INST_PROP(0, size)
#define ERASE_SIZE DT_INST_PROP(0, erase_block_size)

BUILD_ASSERT(ERASE_SIZE % BLK == 0 && DISK_SIZE % ERASE_SIZE == 0);

#define SLOT0 DT_NODELABEL(slot0_partition)
#define SLOT1 DT_NODELABEL(slot1_partition)

#if DT_NODE_EXISTS(SLOT0) && DT_NODE_EXISTS(SLOT1)
#if DT_SAME_NODE(DT_GPARENT(SLOT0), DISK_NODE) && DT_SAME_NODE(DT_GPARENT(SLOT1), DISK_NODE) && \
	DT_REG_SIZE(SLOT0) == DT_REG_SIZE(SLOT1)
#define HAS_SLOTS 1
#define S0 ((off_t)DT_REG_ADDR(SLOT0))
#define S1 ((off_t)DT_REG_ADDR(SLOT1))
#define SZ ((off_t)DT_REG_SIZE(SLOT0))
BUILD_ASSERT(DT_REG_ADDR(SLOT0) % ERASE_SIZE == 0 && DT_REG_ADDR(SLOT1) % ERASE_SIZE == 0 &&
	     DT_REG_SIZE(SLOT0) % ERASE_SIZE == 0);
#endif
#endif

struct sdf_data {
	struct k_mutex lock;
	uint8_t target;
	bool swap;
	uint8_t bounce[BLK] __aligned(4);
};

static const struct flash_parameters sdf_params = {
	.write_block_size = 1,
	.erase_value = 0xff,
};

static const struct flash_pages_layout sdf_layout = {
	.pages_count = DISK_SIZE / ERASE_SIZE,
	.pages_size = ERASE_SIZE,
};

static const uint8_t ff_block[BLK] = {[0 ... BLK - 1] = 0xff};

static const struct device *const sdf_host = DEVICE_DT_GET(DT_INST_BUS(0));

static int ff_data_phase(const struct device *host, struct scsi_xfer *x, int phase)
{
	uint32_t n = (uint32_t)(uintptr_t)x->user;

	if (phase != SCSI_PHASE_DATA_OUT) {
		return -EIO;
	}
	for (; n > 0; n--) {
		int r = scsi_data_out(host, ff_block, BLK, SCSI_XFER_AUTO);

		if (r < 0) {
			return r;
		}
		if (r < (int)BLK) {
			break;
		}
	}
	return 0;
}

/* One READ(10)/WRITE(10). buf == NULL with write: fill with 0xff. */
static int sdf_cmd(struct sdf_data *d, bool write, uint32_t lba, void *buf, uint32_t nblk)
{
	uint8_t cdb[10] = {write ? 0x2a : 0x28};
	uint8_t sense[SCSI_SENSE_LEN];
	int rc = -EIO;

	sys_put_be32(lba, &cdb[2]);
	sys_put_be16((uint16_t)nblk, &cdb[7]);

	for (int attempt = 0; attempt < 2; attempt++) {
		struct scsi_xfer x = {
			.target = d->target,
			.cdb_len = sizeof(cdb),
			.cdb = cdb,
			.dir = write ? SCSI_DIR_OUT : SCSI_DIR_IN,
			.buf = buf,
			.len = nblk * BLK,
			.mode = SCSI_XFER_AUTO,
			.timeout_ms = RW_TIMEOUT_MS,
			.sense = sense,
			.sense_len = sizeof(sense),
		};

		if (write && buf == NULL) {
			x.data_phase = ff_data_phase;
			x.user = (void *)(uintptr_t)nblk;
		}
		rc = scsi_transfer(sdf_host, &x);
		if (rc == 0 && x.status != SCSI_STATUS_GOOD) {
			rc = -EIO;
		}
		if (rc == 0 && x.data_phase == NULL && x.moved != x.len) {
			rc = -EIO;
		}
		if (rc == 0) {
			return 0;
		}
		LOG_WRN("%s lba %u n %u: %d (status %02x, sense key %x)", write ? "write" : "read",
			lba, nblk, rc, x.status, x.sense_valid ? (sense[2] & 0x0f) : 0xff);
	}
	return rc;
}

#ifdef HAS_SLOTS
static off_t sdf_map(const struct sdf_data *d, off_t off)
{
	if (!d->swap) {
		return off;
	}
	if (off >= S0 && off < S0 + SZ) {
		return off - S0 + S1;
	}
	if (off >= S1 && off < S1 + SZ) {
		return off - S1 + S0;
	}
	return off;
}

/* Length of the piece of [off, off+len) that does not cross a slot edge. */
static size_t sdf_piece(off_t off, size_t len)
{
	const off_t edges[] = {S0, S0 + SZ, S1, S1 + SZ};

	for (size_t i = 0; i < ARRAY_SIZE(edges); i++) {
		if (edges[i] > off && (size_t)(edges[i] - off) < len) {
			len = edges[i] - off;
		}
	}
	return len;
}
#else
#define sdf_map(d, off)     (off)
#define sdf_piece(off, len) (len)
#endif

static int sdf_read_phys(struct sdf_data *d, off_t off, uint8_t *buf, size_t len)
{
	while (len > 0) {
		uint32_t lba = off / BLK;
		size_t in = off % BLK;
		size_t n;
		int rc;

		if (in == 0 && len >= BLK) {
			uint32_t nblk = MIN(len / BLK, MAX_XFER_BLOCKS);

			rc = sdf_cmd(d, false, lba, buf, nblk);
			n = nblk * BLK;
		} else {
			rc = sdf_cmd(d, false, lba, d->bounce, 1);
			n = MIN(BLK - in, len);
			memcpy(buf, d->bounce + in, n);
		}
		if (rc < 0) {
			return rc;
		}
		off += n;
		buf += n;
		len -= n;
	}
	return 0;
}

static int sdf_write_phys(struct sdf_data *d, off_t off, const uint8_t *buf, size_t len)
{
	while (len > 0) {
		uint32_t lba = off / BLK;
		size_t in = off % BLK;
		size_t n;
		int rc;

		if (in == 0 && len >= BLK) {
			uint32_t nblk = MIN(len / BLK, MAX_XFER_BLOCKS);

			rc = sdf_cmd(d, true, lba, (void *)buf, nblk);
			n = nblk * BLK;
		} else {
			n = MIN(BLK - in, len);
			rc = sdf_cmd(d, false, lba, d->bounce, 1);
			if (rc == 0) {
				memcpy(d->bounce + in, buf, n);
				rc = sdf_cmd(d, true, lba, d->bounce, 1);
			}
		}
		if (rc < 0) {
			return rc;
		}
		off += n;
		buf += n;
		len -= n;
	}
	return 0;
}

static int sdf_erase_phys(struct sdf_data *d, off_t off, size_t len)
{
	while (len > 0) {
		uint32_t nblk = MIN(len / BLK, MAX_XFER_BLOCKS);
		int rc = sdf_cmd(d, true, off / BLK, NULL, nblk);

		if (rc < 0) {
			return rc;
		}
		off += nblk * BLK;
		len -= nblk * BLK;
	}
	return 0;
}

enum sdf_op { SDF_READ, SDF_WRITE, SDF_ERASE };

static int sdf_access(const struct device *dev, enum sdf_op op, off_t off, void *buf, size_t len)
{
	struct sdf_data *d = dev->data;
	uint8_t *p = buf;
	int rc = 0;

	if (off < 0 || (uint64_t)off + len > DISK_SIZE) {
		return -EINVAL;
	}
	if (op == SDF_ERASE && (off % ERASE_SIZE != 0 || len % ERASE_SIZE != 0)) {
		return -EINVAL;
	}

	k_mutex_lock(&d->lock, K_FOREVER);
	while (rc == 0 && len > 0) {
		size_t n = sdf_piece(off, len);
		off_t phys = sdf_map(d, off);

		switch (op) {
		case SDF_READ:
			rc = sdf_read_phys(d, phys, p, n);
			break;
		case SDF_WRITE:
			rc = sdf_write_phys(d, phys, p, n);
			break;
		default:
			rc = sdf_erase_phys(d, phys, n);
			break;
		}
		off += n;
		len -= n;
		if (p != NULL) {
			p += n;
		}
	}
	k_mutex_unlock(&d->lock);
	return rc;
}

static int sdf_read(const struct device *dev, off_t off, void *buf, size_t len)
{
	return sdf_access(dev, SDF_READ, off, buf, len);
}

static int sdf_write(const struct device *dev, off_t off, const void *buf, size_t len)
{
	return sdf_access(dev, SDF_WRITE, off, (void *)buf, len);
}

static int sdf_erase(const struct device *dev, off_t off, size_t len)
{
	return sdf_access(dev, SDF_ERASE, off, NULL, len);
}

static const struct flash_parameters *sdf_get_parameters(const struct device *dev)
{
	ARG_UNUSED(dev);
	return &sdf_params;
}

static int sdf_get_size(const struct device *dev, uint64_t *size)
{
	ARG_UNUSED(dev);
	*size = DISK_SIZE;
	return 0;
}

#ifdef CONFIG_FLASH_PAGE_LAYOUT
static void sdf_page_layout(const struct device *dev, const struct flash_pages_layout **layout,
			    size_t *layout_size)
{
	ARG_UNUSED(dev);
	*layout = &sdf_layout;
	*layout_size = 1;
}
#endif

int scsi_disk_flash_set_swap(const struct device *dev, bool swap)
{
#ifdef HAS_SLOTS
	struct sdf_data *d = dev->data;

	k_mutex_lock(&d->lock, K_FOREVER);
	d->swap = swap;
	k_mutex_unlock(&d->lock);
	return 0;
#else
	ARG_UNUSED(dev);
	return swap ? -ENOTSUP : 0;
#endif
}

bool scsi_disk_flash_get_swap(const struct device *dev)
{
	const struct sdf_data *d = dev->data;

	return d->swap;
}

uint8_t scsi_disk_flash_target(const struct device *dev)
{
	const struct sdf_data *d = dev->data;

	return d->target;
}

static int sdf_init(const struct device *dev)
{
	struct sdf_data *d = dev->data;

	k_mutex_init(&d->lock);
	d->target = DT_INST_REG_ADDR(0);
#ifdef CONFIG_MAC68K_BOOTINFO
	const struct zboot_info *bi = mac_bootinfo();

	if (bi != NULL && bi->boot_scsi_id < 8) {
		d->target = bi->boot_scsi_id;
	}
#endif
	if (!device_is_ready(sdf_host)) {
		return -ENODEV;
	}
	LOG_INF("boot disk: SCSI ID %u, %u KiB", d->target, DISK_SIZE / 1024);
	return 0;
}

static DEVICE_API(flash, sdf_api) = {
	.read = sdf_read,
	.write = sdf_write,
	.erase = sdf_erase,
	.get_parameters = sdf_get_parameters,
	.get_size = sdf_get_size,
#ifdef CONFIG_FLASH_PAGE_LAYOUT
	.page_layout = sdf_page_layout,
#endif
};

static struct sdf_data sdf_data0;

DEVICE_DT_INST_DEFINE(0, sdf_init, NULL, &sdf_data0, NULL, POST_KERNEL,
		      CONFIG_FLASH_SCSI_DISK_INIT_PRIORITY, &sdf_api);
