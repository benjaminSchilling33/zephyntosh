/*
 * Unit tests of the floppy geometry (<mac/floppy.h>): sizes, GCR zones,
 * block <-> track/side/sector for every format.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <mac/floppy.h>

ZTEST_SUITE(geometry, NULL, NULL, NULL, NULL, NULL);

static const enum floppy_format fmts[] = {
	FLOPPY_FMT_GCR400K, FLOPPY_FMT_GCR800K, FLOPPY_FMT_MFM720K, FLOPPY_FMT_MFM1440K,
};

ZTEST(geometry, test_sizes_and_names)
{
	zassert_equal(floppy_format_blocks(FLOPPY_FMT_GCR400K), 800);
	zassert_equal(floppy_format_blocks(FLOPPY_FMT_GCR800K), 1600);
	zassert_equal(floppy_format_blocks(FLOPPY_FMT_MFM720K), 1440);
	zassert_equal(floppy_format_blocks(FLOPPY_FMT_MFM1440K), 2880);
	zassert_equal(floppy_format_blocks(FLOPPY_FMT_NONE), 0);
	zassert_equal(floppy_format_sides(FLOPPY_FMT_GCR400K), 1);
	zassert_equal(floppy_format_sides(FLOPPY_FMT_MFM1440K), 2);
	zassert_equal(floppy_format_sides(FLOPPY_FMT_NONE), 0);
	zassert_true(floppy_format_is_gcr(FLOPPY_FMT_GCR800K));
	zassert_false(floppy_format_is_gcr(FLOPPY_FMT_MFM720K));
	zassert_str_equal(floppy_format_name(FLOPPY_FMT_GCR800K), "GCR 800K");
	zassert_str_equal(floppy_format_name(FLOPPY_FMT_MFM1440K), "MFM 1440K");
	zassert_str_equal(floppy_format_name((enum floppy_format)42), "none");
}

ZTEST(geometry, test_gcr_zones)
{
	static const unsigned int zone_spt[5] = { 12, 11, 10, 9, 8 };

	for (unsigned int t = 0; t < FLOPPY_TRACKS; t++) {
		zassert_equal(floppy_track_sectors(FLOPPY_FMT_GCR800K, t), zone_spt[t / 16]);
		zassert_equal(floppy_track_sectors(FLOPPY_FMT_GCR400K, t), zone_spt[t / 16]);
		zassert_equal(floppy_track_sectors(FLOPPY_FMT_MFM1440K, t), 18);
		zassert_equal(floppy_track_sectors(FLOPPY_FMT_MFM720K, t), 9);
	}
	zassert_equal(floppy_track_sectors(FLOPPY_FMT_GCR800K, 80), 0);
	zassert_equal(floppy_track_sectors(FLOPPY_FMT_NONE, 0), 0);
}

ZTEST(geometry, test_sectors_add_up)
{
	for (size_t f = 0; f < ARRAY_SIZE(fmts); f++) {
		uint32_t n = 0;

		for (unsigned int t = 0; t < FLOPPY_TRACKS; t++) {
			for (unsigned int s = 0; s < floppy_format_sides(fmts[f]); s++) {
				zassert_equal(floppy_track_first_block(fmts[f], t, s), (int32_t)n);
				n += floppy_track_sectors(fmts[f], t);
			}
		}
		zassert_equal(n, floppy_format_blocks(fmts[f]), "%s",
			      floppy_format_name(fmts[f]));
	}
}

ZTEST(geometry, test_known_blocks)
{
	struct floppy_chs c;

	/* 800K: track 0 side 1 starts at 12, track 1 at 24, zone 2 at 2*(192+176) */
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR800K, 12, &c), 0);
	zassert_true(c.track == 0 && c.side == 1 && c.sector == 0);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR800K, 24, &c), 0);
	zassert_true(c.track == 1 && c.side == 0 && c.sector == 0);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR800K, 736, &c), 0);
	zassert_true(c.track == 32 && c.side == 0 && c.sector == 0);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR800K, 1599, &c), 0);
	zassert_true(c.track == 79 && c.side == 1 && c.sector == 7);
	/* 400K: one side */
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR400K, 12, &c), 0);
	zassert_true(c.track == 1 && c.side == 0 && c.sector == 0);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR400K, 799, &c), 0);
	zassert_true(c.track == 79 && c.side == 0 && c.sector == 7);
	/* MFM: sectors from 1 */
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM1440K, 0, &c), 0);
	zassert_true(c.track == 0 && c.side == 0 && c.sector == 1);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM1440K, 18, &c), 0);
	zassert_true(c.track == 0 && c.side == 1 && c.sector == 1);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM1440K, 2879, &c), 0);
	zassert_true(c.track == 79 && c.side == 1 && c.sector == 18);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM720K, 9, &c), 0);
	zassert_true(c.track == 0 && c.side == 1 && c.sector == 1);
}

ZTEST(geometry, test_roundtrip_every_block)
{
	for (size_t f = 0; f < ARRAY_SIZE(fmts); f++) {
		for (uint32_t b = 0; b < floppy_format_blocks(fmts[f]); b++) {
			struct floppy_chs c;

			zassert_equal(floppy_block_to_chs(fmts[f], b, &c), 0);
			zassert_equal(floppy_chs_to_block(fmts[f], c.track, c.side, c.sector),
				      (int32_t)b, "%s block %u", floppy_format_name(fmts[f]), b);
		}
	}
}

ZTEST(geometry, test_out_of_range)
{
	struct floppy_chs c;

	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR800K, 1600, &c), -EINVAL);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_GCR400K, 800, &c), -EINVAL);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM1440K, 2880, &c), -EINVAL);
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_NONE, 0, &c), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_GCR800K, 80, 0, 0), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_GCR800K, 79, 0, 8), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_GCR800K, 0, 2, 0), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_GCR400K, 0, 1, 0), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_MFM1440K, 0, 0, 0), -EINVAL);
	zassert_equal(floppy_chs_to_block(FLOPPY_FMT_MFM1440K, 0, 0, 19), -EINVAL);
	zassert_equal(floppy_track_first_block(FLOPPY_FMT_NONE, 0, 0), -1);
}
