/*
 * Macintosh floppy formats: geometry, GCR 6&2 coding, MFM CRC.
 *
 * Portable code (lib/floppy/floppy_codec.c): no OS calls, no hardware
 * access, unit-tested on native_sim and qemu (tests/lib/floppy). The SWIM
 * driver (drivers/disk/swim) moves the raw bytes; this module turns them
 * into blocks and back.
 *
 * Formats (all with 512-byte blocks, 80 tracks/cylinders):
 *
 *   GCR 400K   1 side,  zoned: 12/11/10/9/8 sectors on tracks 0-15/16-31/
 *              32-47/48-63/64-79 (constant linear velocity), 800 blocks
 *   GCR 800K   2 sides, same zones, 1600 blocks; block order: track 0
 *              side 0, track 0 side 1, track 1 side 0, ...
 *   MFM 720K   2 sides, 9 sectors per side (IBM System 34), 1440 blocks
 *   MFM 1440K  2 sides, 18 sectors per side, 2880 blocks
 *
 * GCR sectors are numbered from 0, MFM sectors from 1.
 *
 * GCR (Apple 3.5" format, Inside Macintosh II / Guide to the Macintosh
 * Family Hardware): every on-disk byte ("nibble") has its top bit set and
 * holds 6 data bits through a 64-entry table (gcr_enc_table). A sector is
 *
 *   address field: D5 AA 96, track & 0x3F, sector, side<<5 | track>>6,
 *                  format (0x22 two-sided, 0x02 one-sided), checksum (XOR
 *                  of the four), DE AA            (5 coded nibbles)
 *   data field:    D5 AA AD, sector, 699 nibbles = 524 bytes (12 tag bytes
 *                  and 512 data bytes, 3 bytes in 4 nibbles, mixed with a
 *                  running three-byte checksum), 4 checksum nibbles, DE AA
 *
 * The nibbles of the data field after the sector number (703 of them) are
 * what gcr_data_encode() produces and gcr_data_decode() checks.
 *
 * MFM: the SWIM's ISM decodes the bit stream; software only checks the
 * CRC-CCITT (x^16 + x^12 + x^5 + 1, preset 0xFFFF before the three A1
 * sync marks) of the ID and data fields.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_FLOPPY_H_
#define MAC_FLOPPY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- geometry ---- */

#define FLOPPY_BLOCK_SIZE  512
#define FLOPPY_TRACKS      80
#define FLOPPY_MAX_SECTORS 18 /* most sectors on one side of a track (1440K) */

enum floppy_format {
	FLOPPY_FMT_NONE = 0,
	FLOPPY_FMT_GCR400K,
	FLOPPY_FMT_GCR800K,
	FLOPPY_FMT_MFM720K,
	FLOPPY_FMT_MFM1440K,
};

/* Physical place of a block. */
struct floppy_chs {
	uint8_t track;  /* 0..79 */
	uint8_t side;   /* 0..1 */
	uint8_t sector; /* GCR: 0..11, MFM: 1..18 */
};

/* "GCR 800K" etc.; "none" for FLOPPY_FMT_NONE or an unknown value. */
const char *floppy_format_name(enum floppy_format fmt);

/* True for the GCR formats. */
bool floppy_format_is_gcr(enum floppy_format fmt);

/* Number of 512-byte blocks: 800, 1600, 1440, 2880; 0 for none/unknown. */
uint32_t floppy_format_blocks(enum floppy_format fmt);

/* Number of sides: 1 or 2; 0 for none/unknown. */
unsigned int floppy_format_sides(enum floppy_format fmt);

/*
 * Sectors on one side of a track: GCR 12 - track / 16, MFM 9 or 18.
 * 0 if the format is unknown or track >= 80.
 */
unsigned int floppy_track_sectors(enum floppy_format fmt, unsigned int track);

/* First block of a track side; -1 if the format, track or side is invalid. */
int32_t floppy_track_first_block(enum floppy_format fmt, unsigned int track,
				 unsigned int side);

/* Block -> track/side/sector. 0, or -EINVAL if out of range/unknown format. */
int floppy_block_to_chs(enum floppy_format fmt, uint32_t block, struct floppy_chs *chs);

/* Track/side/sector -> block; -EINVAL if any part is out of range. */
int32_t floppy_chs_to_block(enum floppy_format fmt, unsigned int track, unsigned int side,
			    unsigned int sector);

/* ---- GCR 6&2 ---- */

#define GCR_ADDR_NIBBLES 5   /* track, sector, side, format, checksum */
#define GCR_TAG_BYTES    12
#define GCR_SECTOR_BYTES (GCR_TAG_BYTES + FLOPPY_BLOCK_SIZE) /* 524 */
#define GCR_DATA_NIBBLES 703 /* after the sector number: 699 data + 4 checksum */

#define GCR_FORMAT_1SIDE 0x02 /* format byte: interleave 2 */
#define GCR_FORMAT_2SIDE 0x22 /* format byte: bit 5 = two-sided */

/* Address and data field marks (three bytes each) and the epilogue. */
#define GCR_MARK_1       0xD5
#define GCR_MARK_2       0xAA
#define GCR_MARK_ADDR    0x96
#define GCR_MARK_DATA    0xAD
#define GCR_SLIP_1       0xDE
#define GCR_SLIP_2       0xAA

/* 6-bit value -> disk nibble. */
extern const uint8_t gcr_enc_table[64];

/*
 * Disk nibble -> 6-bit value, 0xFF for a byte that is not a valid data
 * nibble (top bit clear, or not in the table, e.g. D5 and AA).
 */
extern const uint8_t gcr_dec_table[256];

static inline int gcr_decode_nibble(uint8_t nibble)
{
	uint8_t v = gcr_dec_table[nibble];

	return v == 0xFF ? -1 : v;
}

struct gcr_addr {
	uint8_t track;  /* 0..79 (low 6 bits in the track nibble, bit 6 in side) */
	uint8_t side;   /* 0..1 */
	uint8_t sector; /* 0..31 */
	uint8_t format; /* GCR_FORMAT_* */
};

/*
 * Decode the five coded nibbles of an address field (after D5 AA 96).
 * Returns 0, -EILSEQ for an invalid nibble, -EBADMSG for a bad checksum.
 */
int gcr_addr_decode(const uint8_t nib[GCR_ADDR_NIBBLES], struct gcr_addr *addr);

/* The five coded nibbles of an address field. */
void gcr_addr_encode(const struct gcr_addr *addr, uint8_t nib[GCR_ADDR_NIBBLES]);

/*
 * Decode the 703 nibbles of a data field that follow the sector number.
 * tags (12 bytes) may be NULL. Returns 0, -EILSEQ for an invalid nibble
 * (data and tags are then undefined), -EBADMSG for a checksum mismatch.
 */
int gcr_data_decode(const uint8_t nib[GCR_DATA_NIBBLES], uint8_t *tags, uint8_t *data);

/*
 * Encode 12 tag bytes (NULL = zeros) and 512 data bytes into the 703
 * nibbles of a data field (without D5 AA AD, the sector number and DE AA).
 */
void gcr_data_encode(const uint8_t *tags, const uint8_t *data, uint8_t nib[GCR_DATA_NIBBLES]);

/* ---- MFM ---- */

#define MFM_SYNC        0xA1   /* sync mark byte (written with a missing clock) */
#define MFM_IDAM        0xFE   /* ID address mark */
#define MFM_DAM         0xFB   /* data address mark */
#define MFM_SIZE_512    2      /* ID size code for 512-byte sectors */
#define MFM_CRC_PRESET  0xFFFF /* before the first A1 */
#define MFM_CRC_SYNC    0xCDB4 /* after A1 A1 A1 */

/* CRC-CCITT (polynomial 0x1021, MSB first) of n bytes, continuing crc. */
uint16_t mfm_crc16(uint16_t crc, const uint8_t *p, size_t n);

struct mfm_id {
	uint8_t cyl;
	uint8_t head;
	uint8_t sector;
	uint8_t size; /* 2 = 512 bytes */
};

/*
 * Check an ID field read after A1 A1 A1: buf = FE C H R N CRC1 CRC2.
 * Returns 0, -EILSEQ if buf[0] is not FE, -EBADMSG for a CRC error.
 */
int mfm_id_check(const uint8_t buf[7], struct mfm_id *id);

/*
 * Check a data field read after A1 A1 A1: buf = FB, 512 data bytes, CRC1,
 * CRC2 (515 bytes). Returns 0, -EILSEQ if buf[0] is not FB (or F8),
 * -EBADMSG for a CRC error.
 */
int mfm_data_check(const uint8_t *buf);

/* ---- Format detection ---- */

/*
 * What the driver found out about a disk (the rules of the SE FDHD ROM's
 * ChkDiskType): a SuperDrive senses high-density media (1440K MFM);
 * otherwise an address field read in GCR mode gives 400K or 800K (its
 * format byte, and a two-sided drive), else an ID field read in MFM mode
 * on a SuperDrive gives 720K (512-byte sectors 1..9) or 1440K (10..18).
 */
struct floppy_probe {
	bool superdrive;            /* the drive does MFM */
	bool two_sided;             /* the drive has two heads */
	bool hd_media;              /* the SuperDrive senses a high-density disk */
	const struct gcr_addr *gcr; /* a GCR address field, or NULL */
	const struct mfm_id *mfm;   /* an MFM ID field, or NULL */
};

/* The format, or FLOPPY_FMT_NONE when what was found does not decide it. */
enum floppy_format floppy_detect(const struct floppy_probe *p);

#ifdef __cplusplus
}
#endif

#endif /* MAC_FLOPPY_H_ */
