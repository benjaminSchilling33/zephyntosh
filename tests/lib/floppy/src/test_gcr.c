/*
 * Unit tests of the GCR 6&2 coding (<mac/floppy.h>): nibble tables,
 * address fields, data fields with the Apple checksum, error detection.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>
#include <zephyr/sys/crc.h>
#include <zephyr/ztest.h>
#include <mac/floppy.h>

ZTEST_SUITE(gcr, NULL, NULL, NULL, NULL, NULL);

ZTEST(gcr, test_nibble_tables_are_inverse)
{
	int valid = 0;

	for (int v = 0; v < 64; v++) {
		zassert_true(gcr_enc_table[v] & 0x80, "nibble %02x has no top bit", gcr_enc_table[v]);
		zassert_equal(gcr_decode_nibble(gcr_enc_table[v]), v);
		if (v > 0) {
			zassert_true(gcr_enc_table[v] > gcr_enc_table[v - 1], "table not sorted");
		}
	}
	for (int b = 0; b < 256; b++) {
		if (gcr_decode_nibble((uint8_t)b) >= 0) {
			valid++;
		}
	}
	zassert_equal(valid, 64);
}

ZTEST(gcr, test_marks_are_not_data_nibbles)
{
	zassert_equal(gcr_decode_nibble(GCR_MARK_1), -1);  /* D5 */
	zassert_equal(gcr_decode_nibble(GCR_MARK_2), -1);  /* AA */
	zassert_equal(gcr_decode_nibble(0x00), -1);
	zassert_equal(gcr_decode_nibble(0x7F), -1);
	/* The marks after D5 AA are data nibbles; DE of the epilogue is too */
	zassert_true(gcr_decode_nibble(GCR_MARK_ADDR) >= 0);
	zassert_true(gcr_decode_nibble(GCR_MARK_DATA) >= 0);
}

ZTEST(gcr, test_addr_roundtrip_every_sector)
{
	uint8_t nib[GCR_ADDR_NIBBLES];
	struct gcr_addr in, out;

	for (unsigned int t = 0; t < FLOPPY_TRACKS; t++) {
		for (unsigned int s = 0; s < 2; s++) {
			for (unsigned int sec = 0; sec < floppy_track_sectors(FLOPPY_FMT_GCR800K, t);
			     sec++) {
				in = (struct gcr_addr){ .track = t, .side = s, .sector = sec,
							.format = GCR_FORMAT_2SIDE };
				gcr_addr_encode(&in, nib);
				zassert_equal(gcr_addr_decode(nib, &out), 0);
				zassert_equal(out.track, t);
				zassert_equal(out.side, s);
				zassert_equal(out.sector, sec);
				zassert_equal(out.format, GCR_FORMAT_2SIDE);
			}
		}
	}
}

ZTEST(gcr, test_addr_known_field)
{
	/* Track 70, side 1, sector 5, 800K: values 6, 5, 0x21, 0x22, sum 0x00 */
	struct gcr_addr a = { .track = 70, .side = 1, .sector = 5, .format = 0x22 };
	uint8_t nib[GCR_ADDR_NIBBLES];
	const uint8_t want[GCR_ADDR_NIBBLES] = {
		gcr_enc_table[6], gcr_enc_table[5], gcr_enc_table[0x21], gcr_enc_table[0x22],
		gcr_enc_table[6 ^ 5 ^ 0x21 ^ 0x22],
	};

	gcr_addr_encode(&a, nib);
	zassert_mem_equal(nib, want, sizeof(want));
}

ZTEST(gcr, test_addr_errors)
{
	struct gcr_addr a = { .track = 3, .side = 0, .sector = 7, .format = 0x22 }, out;
	uint8_t nib[GCR_ADDR_NIBBLES];

	gcr_addr_encode(&a, nib);
	nib[4] = gcr_enc_table[(gcr_decode_nibble(nib[4]) + 1) & 0x3F];
	zassert_equal(gcr_addr_decode(nib, &out), -EBADMSG);
	gcr_addr_encode(&a, nib);
	nib[1] = GCR_MARK_2;
	zassert_equal(gcr_addr_decode(nib, &out), -EILSEQ);
}

static uint8_t tags[GCR_TAG_BYTES], data[FLOPPY_BLOCK_SIZE];
static uint8_t tags2[GCR_TAG_BYTES], data2[FLOPPY_BLOCK_SIZE];
static uint8_t nib[GCR_DATA_NIBBLES];

static void fill(uint32_t seed)
{
	for (int i = 0; i < GCR_TAG_BYTES; i++) {
		tags[i] = (uint8_t)(seed * 3 + i);
	}
	for (int i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
		seed = seed * 1103515245U + 12345U;
		data[i] = (uint8_t)(seed >> 16);
	}
}

ZTEST(gcr, test_data_matches_reference_encoder)
{
	/*
	 * CRC32 of the 703 nibbles from an independent transliteration of the
	 * encoder used to make disk images (Snow's macformat.rs, after
	 * Greaseweazle/FluxEngine/MESS): tags "TAGTAGTAGTAG", data
	 * (i * 7 + 1) & 0xFF; and an all-zero sector.
	 */
	memcpy(tags, "TAGTAGTAGTAG", GCR_TAG_BYTES);
	for (int i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
		data[i] = (uint8_t)(i * 7 + 1);
	}
	gcr_data_encode(tags, data, nib);
	zassert_equal(nib[0], 0xB4);
	zassert_equal(nib[GCR_DATA_NIBBLES - 1], 0xB4);
	zassert_equal(crc32_ieee(nib, sizeof(nib)), 0x1ee630edU);

	memset(data, 0, sizeof(data));
	gcr_data_encode(NULL, data, nib);
	zassert_equal(crc32_ieee(nib, sizeof(nib)), 0xfe98582cU);
	for (int i = 0; i < GCR_DATA_NIBBLES; i++) {
		zassert_equal(nib[i], 0x96);
	}
}

ZTEST(gcr, test_data_roundtrip)
{
	for (uint32_t seed = 1; seed < 40; seed++) {
		fill(seed);
		gcr_data_encode(tags, data, nib);
		for (int i = 0; i < GCR_DATA_NIBBLES; i++) {
			zassert_true(gcr_decode_nibble(nib[i]) >= 0, "bad nibble at %d", i);
		}
		memset(tags2, 0xEE, sizeof(tags2));
		memset(data2, 0xEE, sizeof(data2));
		zassert_equal(gcr_data_decode(nib, tags2, data2), 0);
		zassert_mem_equal(tags2, tags, sizeof(tags));
		zassert_mem_equal(data2, data, sizeof(data));
	}
}

ZTEST(gcr, test_data_extremes)
{
	memset(tags, 0xFF, sizeof(tags));
	memset(data, 0xFF, sizeof(data));
	gcr_data_encode(tags, data, nib);
	zassert_equal(gcr_data_decode(nib, tags2, data2), 0);
	zassert_mem_equal(data2, data, sizeof(data));
	zassert_mem_equal(tags2, tags, sizeof(tags));

	/* NULL tags: encoded as zeros, not returned */
	fill(7);
	gcr_data_encode(NULL, data, nib);
	zassert_equal(gcr_data_decode(nib, NULL, data2), 0);
	zassert_mem_equal(data2, data, sizeof(data));
	zassert_equal(gcr_data_decode(nib, tags2, data2), 0);
	for (int i = 0; i < GCR_TAG_BYTES; i++) {
		zassert_equal(tags2[i], 0);
	}
}

ZTEST(gcr, test_data_detects_any_changed_nibble)
{
	fill(99);
	gcr_data_encode(tags, data, nib);
	for (int i = 0; i < GCR_DATA_NIBBLES; i++) {
		uint8_t keep = nib[i];
		int r;

		/*
		 * Another valid nibble: the checksum must catch it. The first
		 * nibble of the last group carries the top bits of only two
		 * bytes (bits 5-2): change one of those.
		 */
		int flip = (i == GCR_DATA_NIBBLES - 4 - 3) ? 0x04 : 0x01;

		nib[i] = gcr_enc_table[gcr_decode_nibble(keep) ^ flip];
		r = gcr_data_decode(nib, tags2, data2);
		zassert_equal(r, -EBADMSG, "nibble %d changed: %d", i, r);
		/* Not a data nibble */
		nib[i] = 0xD5;
		zassert_equal(gcr_data_decode(nib, tags2, data2), -EILSEQ);
		nib[i] = keep;
	}
	zassert_equal(gcr_data_decode(nib, tags2, data2), 0);
}
