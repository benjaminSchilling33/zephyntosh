/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * MCUmgr image management on the ZBoot boot disk, without MCUboot.
 *
 * MCUmgr (img_mgmt + bootutil) works on slot0/slot1 of the SCSI disk flash
 * (drivers/flash/flash_scsi_disk.c) exactly as with MCUboot in swap mode:
 * upload goes to slot1, "image test/confirm <hash>" writes the MCUboot
 * trailer of slot1, "image confirm" sets image_ok in slot0.
 *
 * This file plays the bootloader's part at the start of every boot:
 *
 *  - Find the disk area ZBoot loaded (boot control block, boot info) and
 *    map it to slot0 (flash driver swap), so the running image is always
 *    slot0 and the other area slot1 - what an MCUboot swap would give.
 *  - slot1 marked for test/permanent: check the MCUboot image (header,
 *    SHA-256 TLV, reset vectors), then point the BCB's primary entry at it
 *    (one 512-byte block write = the commit; trial flag for "test") and
 *    reboot. A failed check cancels the request and the old image keeps
 *    running. ZBoot boots the new image; if it is not confirmed before the
 *    next reset ZBoot boots the previous one again (include/mac/zboot_ota.h).
 *  - Trailer bookkeeping after a switch / revert so that `image list`
 *    shows the MCUboot states (active, confirmed, pending).
 *  - On MCUmgr confirm: clear the trial flag in the BCB.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>

#include <bootutil/bootutil_public.h>

/* Public in bootutil_public.c, prototype only in its private header. */
int boot_write_copy_done(const struct flash_area *fap);

#include <mac/bootinfo.h>
#include <mac/scsi_disk_flash.h>
#include <mac/zboot_ota.h>

#ifdef CONFIG_MCUMGR_GRP_IMG_STATUS_HOOKS
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt_callbacks.h>
#endif

#include "zboot_ota.h"

LOG_MODULE_REGISTER(zboot_ota, CONFIG_ZBOOT_OTA_LOG_LEVEL);

#define DISK_NODE  DT_NODELABEL(bootdisk)
#define ERASE_SIZE DT_PROP(DISK_NODE, erase_block_size)
#define AREA_A     ((uint32_t)DT_REG_ADDR(DT_NODELABEL(slot0_partition)))
#define AREA_B     ((uint32_t)DT_REG_ADDR(DT_NODELABEL(slot1_partition)))
#define AREA_SIZE  ((uint32_t)DT_REG_SIZE(DT_NODELABEL(slot0_partition)))
#define SLOT0_ID   PARTITION_ID(slot0_partition)
#define SLOT1_ID   PARTITION_ID(slot1_partition)
#define BLK        SCSI_DISK_FLASH_BLOCK

#define IMG_MAGIC          0x96f3b83dUL
#define TLV_INFO_MAGIC     0x6907U
#define TLV_PROT_MAGIC     0x6908U
#define TLV_SHA256         0x10U
#define RAM_TOP            0x3F0000UL

static const struct device *const disk = DEVICE_DT_GET(DISK_NODE);

static struct zboot_bcb bcb;
static bool bcb_valid;
static int running_area = -1; /* 0 = area A, 1 = area B */
static uint8_t chunk[1024] __aligned(4);

struct mcuboot_hdr {
	uint32_t magic;
	uint32_t load_addr;
	uint16_t hdr_size;
	uint16_t protect_tlv_size;
	uint32_t img_size;
	uint32_t flags;
	uint8_t ver[8];
	uint32_t pad;
} __packed;

/* ------------------------------------------------------------------ BCB */

static uint32_t bcb_sum(const struct zboot_bcb *b)
{
	const uint32_t *w = (const uint32_t *)b;
	uint32_t sum = 0;

	for (size_t i = 0; i < offsetof(struct zboot_bcb, checksum) / 4; i++) {
		sum += w[i];
	}
	return sum;
}

static int bcb_load(void)
{
	int rc = flash_read(disk, ZBOOT_BCB_LBA * BLK, &bcb, sizeof(bcb));

	bcb_valid = rc == 0 && bcb.magic == ZBOOT_BCB_MAGIC && bcb.version == ZBOOT_BCB_VERSION &&
		    bcb.checksum == bcb_sum(&bcb);
	return rc;
}

static int bcb_store(void)
{
	bcb.magic = ZBOOT_BCB_MAGIC;
	bcb.version = ZBOOT_BCB_VERSION;
	bcb.seq++;
	bcb.checksum = bcb_sum(&bcb);
	bcb_valid = true;
	return flash_write(disk, ZBOOT_BCB_LBA * BLK, &bcb, sizeof(bcb));
}

static int area_of_block(uint32_t block)
{
	uint32_t off = block * BLK;

	if (off >= AREA_A && off < AREA_A + AREA_SIZE) {
		return 0;
	}
	if (off >= AREA_B && off < AREA_B + AREA_SIZE) {
		return 1;
	}
	return -1;
}

/* Disk offset of the area behind a logical slot (0/1). */
static uint32_t slot_phys(int slot)
{
	return ((slot ^ running_area) & 1) ? AREA_B : AREA_A;
}

static bool entry_is(const struct zboot_bcb_entry *e, const struct zboot_info *bi)
{
	return e->len != 0 && bi != NULL && e->len == bi->image_len && e->sum == bi->image_sum;
}

/* -------------------------------------------------------------- SHA-256 */

struct sha256 {
	uint32_t h[8];
	uint8_t buf[64];
	uint32_t n;
	uint64_t total;
};

static const uint32_t sha_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
	0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
	0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
	0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
	0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
	0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
	0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
	0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(struct sha256 *s, const uint8_t *p)
{
	uint32_t w[64];
	uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
	uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];

	for (int i = 0; i < 16; i++) {
		w[i] = sys_get_be32(p + 4 * i);
	}
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) +
			      sha_k[i] + w[i];
		uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));

		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	s->h[0] += a;
	s->h[1] += b;
	s->h[2] += c;
	s->h[3] += d;
	s->h[4] += e;
	s->h[5] += f;
	s->h[6] += g;
	s->h[7] += h;
}

static void sha256_init(struct sha256 *s)
{
	static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
				       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

	memcpy(s->h, iv, sizeof(iv));
	s->n = 0;
	s->total = 0;
}

static void sha256_update(struct sha256 *s, const uint8_t *p, size_t len)
{
	s->total += len;
	while (len > 0) {
		if (s->n == 0 && len >= 64) {
			sha256_block(s, p);
			p += 64;
			len -= 64;
			continue;
		}
		size_t c = MIN(64 - s->n, len);

		memcpy(s->buf + s->n, p, c);
		s->n += c;
		p += c;
		len -= c;
		if (s->n == 64) {
			sha256_block(s, s->buf);
			s->n = 0;
		}
	}
}

static void sha256_final(struct sha256 *s, uint8_t out[32])
{
	uint64_t bits = s->total * 8;
	uint8_t pad[72] = {0x80};
	size_t padlen = (s->n < 56) ? 56 - s->n : 120 - s->n;

	sys_put_be64(bits, pad + padlen);
	sha256_update(s, pad, padlen + 8);
	for (int i = 0; i < 8; i++) {
		sys_put_be32(s->h[i], out + 4 * i);
	}
}

/* ------------------------------------------------------- image checking */

/*
 * Check the MCUboot image in a slot and compute ZBoot's entry for it.
 * Returns 0 if the header, the SHA-256 TLV and the reset vectors are good.
 */
static int check_image(int slot, struct zboot_bcb_entry *entry)
{
	const struct flash_area *fa;
	struct mcuboot_hdr hdr;
	struct sha256 sha;
	uint8_t want[32], got[32];
	uint32_t tlv_off, tlv_end, hash_len, sum_end, total, sum = 0;
	uint8_t tlv[4];
	bool have_hash = false;
	int rc;

	rc = flash_area_open(slot ? SLOT1_ID : SLOT0_ID, &fa);
	if (rc) {
		return rc;
	}
	rc = flash_area_read(fa, 0, &hdr, sizeof(hdr));
	if (rc) {
		goto out;
	}
	rc = -EINVAL;
	if (hdr.magic != IMG_MAGIC || hdr.hdr_size < sizeof(hdr) || hdr.hdr_size % BLK != 0 ||
	    hdr.img_size < 8 || hdr.img_size > AREA_SIZE) {
		LOG_ERR("slot%d: bad MCUboot header (magic %08x hdr %u size %u)", slot, hdr.magic,
			hdr.hdr_size, hdr.img_size);
		goto out;
	}

	/* TLV areas: optional protected (0x6908) then the plain one (0x6907). */
	tlv_off = hdr.hdr_size + hdr.img_size;
	if (hdr.protect_tlv_size != 0) {
		tlv_off += hdr.protect_tlv_size;
	}
	if (flash_area_read(fa, tlv_off, tlv, 4) != 0 || sys_get_be16(tlv) != TLV_INFO_MAGIC) {
		LOG_ERR("slot%d: no TLV area", slot);
		goto out;
	}
	tlv_end = tlv_off + sys_get_be16(tlv + 2);
	if (tlv_end + ERASE_SIZE > AREA_SIZE) {
		LOG_ERR("slot%d: image too large for the slot", slot);
		goto out;
	}
	for (uint32_t off = tlv_off + 4; off + 4 <= tlv_end;) {
		uint16_t len;

		if (flash_area_read(fa, off, tlv, 4) != 0) {
			goto out;
		}
		len = sys_get_be16(tlv + 2);
		if (sys_get_be16(tlv) == TLV_SHA256 && len == 32) {
			if (flash_area_read(fa, off + 4, want, 32) != 0) {
				goto out;
			}
			have_hash = true;
		}
		off += 4 + len;
	}
	if (!have_hash) {
		LOG_ERR("slot%d: no SHA-256 TLV", slot);
		goto out;
	}

	/* One pass: SHA-256 over header + body + protected TLVs, word sum of the body. */
	hash_len = hdr.hdr_size + hdr.img_size + hdr.protect_tlv_size;
	sum_end = hdr.hdr_size + ROUND_UP(hdr.img_size, 4);
	total = MAX(hash_len, sum_end);
	sha256_init(&sha);
	for (uint32_t off = 0; off < total; off += sizeof(chunk)) {
		uint32_t n = MIN(sizeof(chunk), ROUND_UP(total - off, 4));

		if (flash_area_read(fa, off, chunk, n) != 0) {
			rc = -EIO;
			goto out;
		}
		if (off < hash_len) {
			sha256_update(&sha, chunk, MIN(n, hash_len - off));
		}
		if (off == hdr.hdr_size) {
			uint32_t ssp = sys_get_be32(chunk), pc = sys_get_be32(chunk + 4);

			if (ssp == 0 || ssp > RAM_TOP || pc >= hdr.img_size) {
				LOG_ERR("slot%d: bad reset vectors SSP %08x PC %08x", slot, ssp, pc);
				goto out;
			}
		}
		for (uint32_t i = 0; i < n; i += 4) {
			if (off + i >= hdr.hdr_size && off + i < sum_end) {
				sum += sys_get_be32(chunk + i);
			}
		}
	}
	sha256_final(&sha, got);
	if (memcmp(want, got, sizeof(got)) != 0) {
		LOG_ERR("slot%d: SHA-256 mismatch", slot);
		printk("ZBoot OTA: slot%d image hash mismatch\n", slot);
		goto out;
	}

	entry->block = (slot_phys(slot) + hdr.hdr_size) / BLK;
	entry->len = hdr.img_size;
	entry->sum = sum;
	rc = 0;
out:
	flash_area_close(fa);
	return rc;
}

/* Erase the trailer (last erase block) of a slot: MCUboot state "unset". */
static int erase_trailer(int slot)
{
	const struct flash_area *fa;
	int rc = flash_area_open(slot ? SLOT1_ID : SLOT0_ID, &fa);

	if (rc == 0) {
		rc = flash_area_erase(fa, flash_area_get_size(fa) - ERASE_SIZE, ERASE_SIZE);
		flash_area_close(fa);
	}
	return rc;
}

static bool trailer_unset(int slot)
{
	struct boot_swap_state st;

	return boot_read_swap_state_by_id(slot ? SLOT1_ID : SLOT0_ID, &st) == 0 &&
	       st.magic == BOOT_MAGIC_UNSET;
}

/* ------------------------------------------------------------ boot step */

static void apply_update(bool permanent, const struct zboot_info *bi)
{
	struct zboot_bcb_entry next, cur = {0};

	if (bi == NULL || bi->loader_version < ZBOOT_BCB_MIN_LOADER) {
		printk("ZBoot OTA: loader too old (v%u), rewrite the disk image to enable updates\n",
		       bi ? bi->loader_version : 0);
		return;
	}
	int64_t t0 = k_uptime_get();

	printk("ZBoot OTA: checking the image in slot1 (SHA-256, takes a few minutes)...\n");
	if (check_image(1, &next) != 0) {
		printk("ZBoot OTA: slot1 image rejected, update cancelled\n");
		(void)erase_trailer(1);
		return;
	}

	if (bcb_valid && entry_is(&bcb.primary, bi)) {
		cur = bcb.primary;
	} else {
		/* Header-booted (no BCB yet): describe the running image. */
		struct mcuboot_hdr hdr;

		if (flash_read(disk, slot_phys(0), &hdr, sizeof(hdr)) == 0 &&
		    hdr.magic == IMG_MAGIC && hdr.hdr_size % BLK == 0) {
			cur.block = (slot_phys(0) + hdr.hdr_size) / BLK;
			cur.len = bi->image_len;
			cur.sum = bi->image_sum;
		}
	}

	/* The running image becomes slot1: its trailer must not look pending. */
	if (erase_trailer(0) != 0) {
		printk("ZBoot OTA: disk write failed, update cancelled\n");
		return;
	}

	uint32_t seq = bcb_valid ? bcb.seq : 0;

	memset(&bcb, 0, sizeof(bcb));
	bcb.seq = seq;
	bcb.primary = next;
	bcb.fallback = cur;
	bcb.flags = permanent ? 0 : ZBOOT_BCB_F_TRIAL;
	if (bcb_store() != 0) {
		printk("ZBoot OTA: writing the boot control block failed\n");
		return;
	}
	printk("ZBoot OTA: slot1 image OK (%u bytes, checked in %u ms), %s boot; restarting\n",
	       next.len, (uint32_t)(k_uptime_get() - t0), permanent ? "permanent" : "test");
	k_msleep(500);
	sys_reboot(SYS_REBOOT_COLD);
}

static int zboot_ota_init(void)
{
	const struct zboot_info *bi = mac_bootinfo();
	int swap_type;

	if (!device_is_ready(disk)) {
		LOG_ERR("boot disk not ready");
		return 0;
	}
	if (bcb_load() != 0) {
		LOG_ERR("cannot read the boot control block");
		return 0;
	}

	/* Which area is running? BCB entry matching the boot info, else area A. */
	running_area = 0;
	if (bcb_valid && entry_is(&bcb.primary, bi)) {
		running_area = MAX(area_of_block(bcb.primary.block), 0);
	} else if (bcb_valid && entry_is(&bcb.fallback, bi)) {
		running_area = MAX(area_of_block(bcb.fallback.block), 0);
	}
	(void)scsi_disk_flash_set_swap(disk, running_area == 1);
	LOG_INF("running from area %c, BCB %s flags %x", 'A' + running_area,
		bcb_valid ? "valid" : "none", bcb_valid ? bcb.flags : 0);

	if (bcb_valid && entry_is(&bcb.primary, bi)) {
		if (bcb.flags & ZBOOT_BCB_F_REVERTED) {
			printk("ZBoot OTA: update not confirmed, reverted to the previous image\n");
			if (erase_trailer(1) == 0) {
				bcb.flags &= ~ZBOOT_BCB_F_REVERTED;
				(void)bcb_store();
			}
		}
		if ((bcb.flags & ZBOOT_BCB_F_TRIAL) && (bcb.flags & ZBOOT_BCB_F_TRIED)) {
			struct boot_swap_state st;

			/* Like MCUboot after a test swap: copy_done set, image_ok not. */
			if (boot_read_swap_state_by_id(SLOT0_ID, &st) == 0 &&
			    st.magic == BOOT_MAGIC_GOOD && st.copy_done != BOOT_FLAG_SET) {
				const struct flash_area *fa;

				if (flash_area_open(SLOT0_ID, &fa) == 0) {
					(void)boot_write_copy_done(fa);
					flash_area_close(fa);
				}
			}
			printk("ZBoot OTA: test boot of a new image; confirm it "
			       "(mcumgr image confirm / ota confirm) or the next reset reverts\n");
		}
	}

	swap_type = mcuboot_swap_type();
	if (swap_type == BOOT_SWAP_TYPE_TEST || swap_type == BOOT_SWAP_TYPE_PERM) {
		apply_update(swap_type == BOOT_SWAP_TYPE_PERM, bi);
	}
	return 0;
}

SYS_INIT(zboot_ota_init, APPLICATION, CONFIG_ZBOOT_OTA_INIT_PRIORITY);

/* ------------------------------------------------------------- confirm */

int zboot_ota_confirmed(void)
{
	const struct zboot_info *bi = mac_bootinfo();

	if (bcb_load() != 0) {
		return -EIO;
	}
	if (bcb_valid && (bcb.flags & (ZBOOT_BCB_F_TRIAL | ZBOOT_BCB_F_TRIED)) &&
	    entry_is(&bcb.primary, bi)) {
		bcb.flags &= ~(ZBOOT_BCB_F_TRIAL | ZBOOT_BCB_F_TRIED);
		printk("ZBoot OTA: running image confirmed\n");
		return bcb_store();
	}
	return 0;
}

int zboot_ota_confirm(void)
{
	int rc = boot_write_img_confirmed();

	return rc ? rc : zboot_ota_confirmed();
}

int zboot_ota_status(struct zboot_ota_info *info)
{
	int rc = bcb_load();

	memset(info, 0, sizeof(*info));
	info->running_area = running_area;
	info->bcb_valid = bcb_valid;
	info->bcb = bcb;
	info->swap_type = mcuboot_swap_type();
	info->slot1_trailer_unset = trailer_unset(1);
	return rc;
}

#ifdef CONFIG_MCUMGR_GRP_IMG_STATUS_HOOKS
static enum mgmt_cb_return confirm_cb(uint32_t event, enum mgmt_cb_return prev_status,
				      int32_t *rc, uint16_t *group, bool *abort_more, void *data,
				      size_t data_size)
{
	ARG_UNUSED(prev_status);
	ARG_UNUSED(rc);
	ARG_UNUSED(group);
	ARG_UNUSED(abort_more);
	ARG_UNUSED(data);
	ARG_UNUSED(data_size);

	if (event == MGMT_EVT_OP_IMG_MGMT_DFU_CONFIRMED) {
		(void)zboot_ota_confirmed();
	}
	return MGMT_CB_OK;
}

static struct mgmt_callback confirm_hook = {
	.callback = confirm_cb,
	.event_id = MGMT_EVT_OP_IMG_MGMT_DFU_CONFIRMED,
};

static int zboot_ota_hooks_init(void)
{
	mgmt_callback_register(&confirm_hook);
	return 0;
}

SYS_INIT(zboot_ota_hooks_init, APPLICATION, CONFIG_ZBOOT_OTA_INIT_PRIORITY);
#endif
