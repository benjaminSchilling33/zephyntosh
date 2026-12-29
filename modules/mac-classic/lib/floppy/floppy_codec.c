/*
 * Macintosh floppy formats: geometry, GCR 6&2 coding, MFM CRC
 * (<mac/floppy.h>). Portable, no OS calls.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <mac/floppy.h>

/* ---- geometry ---- */

const char *floppy_format_name(enum floppy_format fmt)
{
	switch (fmt) {
	case FLOPPY_FMT_GCR400K:
		return "GCR 400K";
	case FLOPPY_FMT_GCR800K:
		return "GCR 800K";
	case FLOPPY_FMT_MFM720K:
		return "MFM 720K";
	case FLOPPY_FMT_MFM1440K:
		return "MFM 1440K";
	default:
		return "none";
	}
}

bool floppy_format_is_gcr(enum floppy_format fmt)
{
	return fmt == FLOPPY_FMT_GCR400K || fmt == FLOPPY_FMT_GCR800K;
}

uint32_t floppy_format_blocks(enum floppy_format fmt)
{
	switch (fmt) {
	case FLOPPY_FMT_GCR400K:
		return 800;
	case FLOPPY_FMT_GCR800K:
		return 1600;
	case FLOPPY_FMT_MFM720K:
		return 1440;
	case FLOPPY_FMT_MFM1440K:
		return 2880;
	default:
		return 0;
	}
}

unsigned int floppy_format_sides(enum floppy_format fmt)
{
	switch (fmt) {
	case FLOPPY_FMT_GCR400K:
		return 1;
	case FLOPPY_FMT_GCR800K:
	case FLOPPY_FMT_MFM720K:
	case FLOPPY_FMT_MFM1440K:
		return 2;
	default:
		return 0;
	}
}

unsigned int floppy_track_sectors(enum floppy_format fmt, unsigned int track)
{
	if (track >= FLOPPY_TRACKS) {
		return 0;
	}
	switch (fmt) {
	case FLOPPY_FMT_GCR400K:
	case FLOPPY_FMT_GCR800K:
		return 12 - track / 16;
	case FLOPPY_FMT_MFM720K:
		return 9;
	case FLOPPY_FMT_MFM1440K:
		return 18;
	default:
		return 0;
	}
}

/* Sectors on one side of every track below `track`. */
static uint32_t gcr_sectors_below(unsigned int track)
{
	uint32_t n = 0;
	unsigned int zone;

	for (zone = 0; zone < track / 16; zone++) {
		n += 16 * (12 - zone);
	}
	return n + (track % 16) * (12 - track / 16);
}

int32_t floppy_track_first_block(enum floppy_format fmt, unsigned int track,
				 unsigned int side)
{
	unsigned int sides = floppy_format_sides(fmt);

	if (sides == 0 || track >= FLOPPY_TRACKS || side >= sides) {
		return -1;
	}
	if (floppy_format_is_gcr(fmt)) {
		return (int32_t)(gcr_sectors_below(track) * sides +
				 side * floppy_track_sectors(fmt, track));
	}
	return (int32_t)((track * 2 + side) * floppy_track_sectors(fmt, track));
}

int floppy_block_to_chs(enum floppy_format fmt, uint32_t block, struct floppy_chs *chs)
{
	unsigned int sides = floppy_format_sides(fmt);

	if (sides == 0 || block >= floppy_format_blocks(fmt)) {
		return -EINVAL;
	}
	if (floppy_format_is_gcr(fmt)) {
		unsigned int track = 0;
		uint32_t per;

		/* Whole zones first, then tracks of the zone. */
		while ((per = 16U * (12U - track / 16) * sides) <= block) {
			block -= per;
			track += 16;
		}
		per = (12U - track / 16) * sides;
		track += block / per;
		block %= per;
		chs->track = (uint8_t)track;
		chs->side = (uint8_t)(block / (12U - track / 16));
		chs->sector = (uint8_t)(block % (12U - track / 16));
	} else {
		unsigned int spt = floppy_track_sectors(fmt, 0);

		chs->track = (uint8_t)(block / (spt * 2));
		chs->side = (uint8_t)((block / spt) % 2);
		chs->sector = (uint8_t)(block % spt + 1);
	}
	return 0;
}

int32_t floppy_chs_to_block(enum floppy_format fmt, unsigned int track, unsigned int side,
			    unsigned int sector)
{
	int32_t first = floppy_track_first_block(fmt, track, side);
	unsigned int spt = floppy_track_sectors(fmt, track);

	if (first < 0) {
		return -EINVAL;
	}
	if (floppy_format_is_gcr(fmt)) {
		if (sector >= spt) {
			return -EINVAL;
		}
		return first + (int32_t)sector;
	}
	if (sector < 1 || sector > spt) {
		return -EINVAL;
	}
	return first + (int32_t)sector - 1;
}

/* ---- GCR 6&2 ---- */

const uint8_t gcr_enc_table[64] = {
	0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6,
	0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
	0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC,
	0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
	0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE,
	0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
	0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6,
	0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF,
};

const uint8_t gcr_dec_table[256] = {
	/* 00 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 08 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 10 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 18 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 20 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 28 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 30 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 38 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 40 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 48 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 50 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 58 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 60 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 68 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 70 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 78 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 80 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 88 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* 90 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x01,
	/* 98 */ 0xFF, 0xFF, 0x02, 0x03, 0xFF, 0x04, 0x05, 0x06,
	/* A0 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x07, 0x08,
	/* A8 */ 0xFF, 0xFF, 0xFF, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
	/* B0 */ 0xFF, 0xFF, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13,
	/* B8 */ 0xFF, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A,
	/* C0 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	/* C8 */ 0xFF, 0xFF, 0xFF, 0x1B, 0xFF, 0x1C, 0x1D, 0x1E,
	/* D0 */ 0xFF, 0xFF, 0xFF, 0x1F, 0xFF, 0xFF, 0x20, 0x21,
	/* D8 */ 0xFF, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
	/* E0 */ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x29, 0x2A, 0x2B,
	/* E8 */ 0xFF, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32,
	/* F0 */ 0xFF, 0xFF, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
	/* F8 */ 0xFF, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
};

int gcr_addr_decode(const uint8_t nib[GCR_ADDR_NIBBLES], struct gcr_addr *addr)
{
	uint8_t v[GCR_ADDR_NIBBLES];

	for (int i = 0; i < GCR_ADDR_NIBBLES; i++) {
		v[i] = gcr_dec_table[nib[i]];
		if (v[i] == 0xFF) {
			return -EILSEQ;
		}
	}
	if ((v[0] ^ v[1] ^ v[2] ^ v[3]) != v[4]) {
		return -EBADMSG;
	}
	addr->track = (uint8_t)(v[0] | ((v[2] & 0x01) << 6));
	addr->sector = v[1];
	addr->side = (v[2] >> 5) & 1;
	addr->format = v[3];
	return 0;
}

void gcr_addr_encode(const struct gcr_addr *addr, uint8_t nib[GCR_ADDR_NIBBLES])
{
	uint8_t v0 = addr->track & 0x3F;
	uint8_t v1 = addr->sector & 0x3F;
	uint8_t v2 = (uint8_t)(((addr->side & 1) << 5) | ((addr->track >> 6) & 1));
	uint8_t v3 = addr->format & 0x3F;

	nib[0] = gcr_enc_table[v0];
	nib[1] = gcr_enc_table[v1];
	nib[2] = gcr_enc_table[v2];
	nib[3] = gcr_enc_table[v3];
	nib[4] = gcr_enc_table[v0 ^ v1 ^ v2 ^ v3];
}

/*
 * The 524 sector bytes are taken three at a time (b1, b2, b3; the last
 * group has only two). Each byte is XORed with one of three running sums
 * c1..c3 before it is written, and the sums are updated from the plain
 * bytes with end-around carries, c1 rotated left once per group:
 *
 *   c1 = rol(c1); c3 += b1 + carry(c1);   out1 = b1 ^ c1
 *                 c2 += b2 + carry(c3);   out2 = b2 ^ c3
 *                 c1 += b3 + carry(c2);   out3 = b3 ^ c2
 *
 * Each group is four nibbles: the top two bits of out1..out3, then the
 * low six bits of each. The checksum is four more nibbles: the top bits of
 * c1..c3, then their low six bits (c3, c2, c1).
 */

/* Three bytes from i -> four nibbles at o (the inverse of a decode group) */
#define GCR_ENC_2()                                                                        \
	do {                                                                               \
		c1 = (uint16_t)((c1 & 0xFF) << 1);                                         \
		if (c1 & 0x100) {                                                          \
			c1++;                                                              \
		}                                                                          \
		b1 = *i++;                                                                 \
		c3 += b1;                                                                  \
		if (c1 & 0x100) {                                                          \
			c3++;                                                              \
			c1 &= 0xFF;                                                        \
		}                                                                          \
		w1 = b1 ^ (uint8_t)c1;                                                     \
		b2 = *i++;                                                                 \
		c2 += b2;                                                                  \
		if (c3 > 0xFF) {                                                           \
			c2++;                                                              \
			c3 &= 0xFF;                                                        \
		}                                                                          \
		w2 = b2 ^ (uint8_t)c3;                                                     \
	} while (0)

#define GCR_ENC_3()                                                                        \
	do {                                                                               \
		b3 = *i++;                                                                 \
		c1 += b3;                                                                  \
		if (c2 > 0xFF) {                                                           \
			c1++;                                                              \
			c2 &= 0xFF;                                                        \
		}                                                                          \
		w3 = b3 ^ (uint8_t)c2;                                                     \
		o[0] = gcr_enc_table[((w1 >> 2) & 0x30) | ((w2 >> 4) & 0x0C) | (w3 >> 6)];  \
		o[1] = gcr_enc_table[w1 & 0x3F];                                           \
		o[2] = gcr_enc_table[w2 & 0x3F];                                           \
		o[3] = gcr_enc_table[w3 & 0x3F];                                           \
		o += 4;                                                                    \
	} while (0)

void gcr_data_encode(const uint8_t *tags, const uint8_t *data, uint8_t nib[GCR_DATA_NIBBLES])
{
	static const uint8_t no_tags[GCR_TAG_BYTES];
	const uint8_t *i = tags != NULL ? tags : no_tags;
	uint8_t *o = nib;
	uint16_t c1 = 0, c2 = 0, c3 = 0;
	uint8_t b1, b2, b3, w1, w2, w3;

	/* 524 bytes = 174 groups of three + 2: the 12 tag bytes are groups 0-3 */
	for (int g = 0; g < GCR_TAG_BYTES / 3; g++) {
		GCR_ENC_2();
		GCR_ENC_3();
	}
	i = data;
	for (int g = 0; g < (FLOPPY_BLOCK_SIZE - 2) / 3; g++) {
		GCR_ENC_2();
		GCR_ENC_3();
	}
	/* last group: two bytes, three nibbles */
	GCR_ENC_2();
	o[0] = gcr_enc_table[((w1 >> 2) & 0x30) | ((w2 >> 4) & 0x0C)];
	o[1] = gcr_enc_table[w1 & 0x3F];
	o[2] = gcr_enc_table[w2 & 0x3F];
	o += 3;

	o[0] = gcr_enc_table[((c1 >> 6) & 0x03) | ((c2 >> 4) & 0x0C) | ((c3 >> 2) & 0x30)];
	o[1] = gcr_enc_table[c3 & 0x3F];
	o[2] = gcr_enc_table[c2 & 0x3F];
	o[3] = gcr_enc_table[c1 & 0x3F];
}

/*
 * One group of four nibbles -> three bytes at o, running the three checksum
 * bytes (Apple's 6&2 data field algorithm). Invalid nibbles decode to 0xFF:
 * `bad` collects them (bit 7) for one test at the end. Kept as macros so
 * that c1..c3, p and o stay in registers on the 68000, where this runs
 * between sector reads.
 */
#define GCR_DEC4()                                                                         \
	do {                                                                               \
		v0 = gcr_dec_table[p[0]];                                                  \
		v1 = gcr_dec_table[p[1]];                                                  \
		v2 = gcr_dec_table[p[2]];                                                  \
		bad |= v0 | v1 | v2;                                                       \
	} while (0)

#define GCR_BYTES_2()                                                                      \
	do {                                                                               \
		c1 = (uint16_t)((c1 & 0xFF) << 1);                                         \
		if (c1 & 0x100) {                                                          \
			c1++;                                                              \
		}                                                                          \
		b = (uint8_t)((v1 | ((v0 << 2) & 0xC0)) ^ (uint8_t)c1);                    \
		c3 += b;                                                                   \
		if (c1 & 0x100) {                                                          \
			c3++;                                                              \
			c1 &= 0xFF;                                                        \
		}                                                                          \
		*o++ = b;                                                                  \
		if (c3 > 0xFF) {                                                           \
			c2++;                                                              \
			c3 &= 0xFF;                                                        \
		}                                                                          \
		b = (uint8_t)((v2 | ((v0 << 4) & 0xC0)) ^ (uint8_t)c3);                    \
		c2 += b;                                                                   \
		*o++ = b;                                                                  \
	} while (0)

#define GCR_BYTE_3()                                                                       \
	do {                                                                               \
		v3 = gcr_dec_table[p[3]];                                                  \
		bad |= v3;                                                                 \
		if (c2 > 0xFF) {                                                           \
			c1++;                                                              \
			c2 &= 0xFF;                                                        \
		}                                                                          \
		b = (uint8_t)((v3 | ((v0 << 6) & 0xC0)) ^ (uint8_t)c2);                    \
		c1 += b;                                                                   \
		*o++ = b;                                                                  \
	} while (0)

int gcr_data_decode(const uint8_t nib[GCR_DATA_NIBBLES], uint8_t *tags, uint8_t *data)
{
	uint8_t tagbuf[GCR_TAG_BYTES];
	const uint8_t *p = nib;
	uint8_t *o = tags != NULL ? tags : tagbuf;
	uint16_t c1 = 0, c2 = 0, c3 = 0;
	uint8_t v0, v1, v2, v3, b, bad = 0;

	/* 524 bytes = 174 groups of three + 2: the 12 tag bytes are groups 0-3 */
	for (int g = 0; g < GCR_TAG_BYTES / 3; g++) {
		GCR_DEC4();
		GCR_BYTES_2();
		GCR_BYTE_3();
		p += 4;
	}
	o = data;
	for (int g = 0; g < (FLOPPY_BLOCK_SIZE - 2) / 3; g++) {
		GCR_DEC4();
		GCR_BYTES_2();
		GCR_BYTE_3();
		p += 4;
	}
	/* last group: three nibbles, two bytes */
	GCR_DEC4();
	GCR_BYTES_2();
	p += 3;

	v0 = gcr_dec_table[p[0]];
	v1 = gcr_dec_table[p[1]];
	v2 = gcr_dec_table[p[2]];
	v3 = gcr_dec_table[p[3]];
	if ((bad | v0 | v1 | v2 | v3) & 0x80) {
		return -EILSEQ;
	}
	if (v0 != (((c1 >> 6) & 0x03) | ((c2 >> 4) & 0x0C) | ((c3 >> 2) & 0x30)) ||
	    v1 != (c3 & 0x3F) || v2 != (c2 & 0x3F) || v3 != (c1 & 0x3F)) {
		return -EBADMSG;
	}
	return 0;
}

/* ---- MFM ---- */

/* CRC-CCITT of each byte value (polynomial 0x1021, MSB first) */
static const uint16_t crc_table[256] = {
	0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50A5, 0x60C6, 0x70E7,
	0x8108, 0x9129, 0xA14A, 0xB16B, 0xC18C, 0xD1AD, 0xE1CE, 0xF1EF,
	0x1231, 0x0210, 0x3273, 0x2252, 0x52B5, 0x4294, 0x72F7, 0x62D6,
	0x9339, 0x8318, 0xB37B, 0xA35A, 0xD3BD, 0xC39C, 0xF3FF, 0xE3DE,
	0x2462, 0x3443, 0x0420, 0x1401, 0x64E6, 0x74C7, 0x44A4, 0x5485,
	0xA56A, 0xB54B, 0x8528, 0x9509, 0xE5EE, 0xF5CF, 0xC5AC, 0xD58D,
	0x3653, 0x2672, 0x1611, 0x0630, 0x76D7, 0x66F6, 0x5695, 0x46B4,
	0xB75B, 0xA77A, 0x9719, 0x8738, 0xF7DF, 0xE7FE, 0xD79D, 0xC7BC,
	0x48C4, 0x58E5, 0x6886, 0x78A7, 0x0840, 0x1861, 0x2802, 0x3823,
	0xC9CC, 0xD9ED, 0xE98E, 0xF9AF, 0x8948, 0x9969, 0xA90A, 0xB92B,
	0x5AF5, 0x4AD4, 0x7AB7, 0x6A96, 0x1A71, 0x0A50, 0x3A33, 0x2A12,
	0xDBFD, 0xCBDC, 0xFBBF, 0xEB9E, 0x9B79, 0x8B58, 0xBB3B, 0xAB1A,
	0x6CA6, 0x7C87, 0x4CE4, 0x5CC5, 0x2C22, 0x3C03, 0x0C60, 0x1C41,
	0xEDAE, 0xFD8F, 0xCDEC, 0xDDCD, 0xAD2A, 0xBD0B, 0x8D68, 0x9D49,
	0x7E97, 0x6EB6, 0x5ED5, 0x4EF4, 0x3E13, 0x2E32, 0x1E51, 0x0E70,
	0xFF9F, 0xEFBE, 0xDFDD, 0xCFFC, 0xBF1B, 0xAF3A, 0x9F59, 0x8F78,
	0x9188, 0x81A9, 0xB1CA, 0xA1EB, 0xD10C, 0xC12D, 0xF14E, 0xE16F,
	0x1080, 0x00A1, 0x30C2, 0x20E3, 0x5004, 0x4025, 0x7046, 0x6067,
	0x83B9, 0x9398, 0xA3FB, 0xB3DA, 0xC33D, 0xD31C, 0xE37F, 0xF35E,
	0x02B1, 0x1290, 0x22F3, 0x32D2, 0x4235, 0x5214, 0x6277, 0x7256,
	0xB5EA, 0xA5CB, 0x95A8, 0x8589, 0xF56E, 0xE54F, 0xD52C, 0xC50D,
	0x34E2, 0x24C3, 0x14A0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
	0xA7DB, 0xB7FA, 0x8799, 0x97B8, 0xE75F, 0xF77E, 0xC71D, 0xD73C,
	0x26D3, 0x36F2, 0x0691, 0x16B0, 0x6657, 0x7676, 0x4615, 0x5634,
	0xD94C, 0xC96D, 0xF90E, 0xE92F, 0x99C8, 0x89E9, 0xB98A, 0xA9AB,
	0x5844, 0x4865, 0x7806, 0x6827, 0x18C0, 0x08E1, 0x3882, 0x28A3,
	0xCB7D, 0xDB5C, 0xEB3F, 0xFB1E, 0x8BF9, 0x9BD8, 0xABBB, 0xBB9A,
	0x4A75, 0x5A54, 0x6A37, 0x7A16, 0x0AF1, 0x1AD0, 0x2AB3, 0x3A92,
	0xFD2E, 0xED0F, 0xDD6C, 0xCD4D, 0xBDAA, 0xAD8B, 0x9DE8, 0x8DC9,
	0x7C26, 0x6C07, 0x5C64, 0x4C45, 0x3CA2, 0x2C83, 0x1CE0, 0x0CC1,
	0xEF1F, 0xFF3E, 0xCF5D, 0xDF7C, 0xAF9B, 0xBFBA, 0x8FD9, 0x9FF8,
	0x6E17, 0x7E36, 0x4E55, 0x5E74, 0x2E93, 0x3EB2, 0x0ED1, 0x1EF0,
};

uint16_t mfm_crc16(uint16_t crc, const uint8_t *p, size_t n)
{
	while (n--) {
		crc = (uint16_t)((crc << 8) ^ crc_table[(crc >> 8) ^ *p++]);
	}
	return crc;
}

int mfm_id_check(const uint8_t buf[7], struct mfm_id *id)
{
	if (buf[0] != MFM_IDAM) {
		return -EILSEQ;
	}
	if (mfm_crc16(MFM_CRC_SYNC, buf, 7) != 0) {
		return -EBADMSG;
	}
	id->cyl = buf[1];
	id->head = buf[2];
	id->sector = buf[3];
	id->size = buf[4];
	return 0;
}

int mfm_data_check(const uint8_t *buf)
{
	/* F8 = deleted data mark, still readable */
	if (buf[0] != MFM_DAM && buf[0] != 0xF8) {
		return -EILSEQ;
	}
	if (mfm_crc16(MFM_CRC_SYNC, buf, 1 + FLOPPY_BLOCK_SIZE + 2) != 0) {
		return -EBADMSG;
	}
	return 0;
}

enum floppy_format floppy_detect(const struct floppy_probe *p)
{
	if (p->superdrive && p->hd_media) {
		return FLOPPY_FMT_MFM1440K;
	}
	if (p->gcr != NULL) {
		return (p->gcr->format & 0x20) && p->two_sided ? FLOPPY_FMT_GCR800K
							       : FLOPPY_FMT_GCR400K;
	}
	if (p->superdrive && p->mfm != NULL && p->mfm->size == MFM_SIZE_512 &&
	    p->mfm->sector >= 1 && p->mfm->sector <= 18 && p->mfm->head <= 1 &&
	    p->mfm->cyl < FLOPPY_TRACKS) {
		return p->mfm->sector > 9 ? FLOPPY_FMT_MFM1440K : FLOPPY_FMT_MFM720K;
	}
	return FLOPPY_FMT_NONE;
}
