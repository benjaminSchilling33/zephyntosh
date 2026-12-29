/*
 * Unit tests of the MFM format handling on synthetic tracks, for 720K
 * (which the Snow emulator cannot provide) and 1440K: whole IBM System 34
 * tracks are built and MFM-encoded bit by bit (clock bits, A1 sync marks
 * with a missing clock), then decoded from an arbitrary rotational
 * position the way the ISM delivers them (sync search, mark, bytes) and
 * checked with mfm_id_check(), mfm_data_check(), floppy_detect() and the
 * block mapping (floppy_chs_to_block()). Also the format detection rules
 * (floppy_detect()) for every kind of disk and drive.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <mac/floppy.h>

ZTEST_SUITE(mfm_tracks, NULL, NULL, NULL, NULL, NULL);

/* Bytes per revolution at 300 rpm: 250 kbit/s (720K), 500 kbit/s (1440K) */
#define DD_TRACK_BYTES 6250
#define HD_TRACK_BYTES 12500
#define MAX_TRACK      HD_TRACK_BYTES
#define SYNC_CELLS     0x4489 /* A1 with the clock between bits 4 and 5 missing */

/* Track bytes and which of them are A1 sync marks */
static uint8_t trk[MAX_TRACK];
static bool trk_sync[MAX_TRACK];
static size_t trk_len;
/* MFM cells of one revolution, 16 per byte, MSB first */
static uint8_t cells[MAX_TRACK * 2];

static uint8_t pattern(uint32_t block, unsigned int i)
{
	return (uint8_t)(block * 7U + i * 13U + (i >> 8));
}

static void put(uint8_t v, size_t n)
{
	while (n--) {
		trk_sync[trk_len] = false;
		trk[trk_len++] = v;
	}
}

static void put_sync(void)
{
	for (int i = 0; i < 3; i++) {
		trk_sync[trk_len] = true;
		trk[trk_len++] = MFM_SYNC;
	}
}

static void put_crc(size_t from)
{
	uint16_t crc = mfm_crc16(MFM_CRC_SYNC, &trk[from], trk_len - from);

	put((uint8_t)(crc >> 8), 1);
	put((uint8_t)crc, 1);
}

/* One side of a track in the IBM System 34 layout, sectors 1..n in order */
static void build_track(enum floppy_format fmt, unsigned int cyl, unsigned int head)
{
	unsigned int n = floppy_track_sectors(fmt, cyl);
	size_t gap3 = fmt == FLOPPY_FMT_MFM720K ? 80 : 108;
	size_t len = fmt == FLOPPY_FMT_MFM720K ? DD_TRACK_BYTES : HD_TRACK_BYTES;

	trk_len = 0;
	put(0x4E, 80); /* gap 4a (no index mark: the driver does not need it) */
	put(0x4E, 50); /* gap 1 */
	for (unsigned int r = 1; r <= n; r++) {
		int32_t block = floppy_chs_to_block(fmt, cyl, head, r);
		size_t from;

		put(0x00, 12);
		put_sync();
		/* the CRCs cover A1 A1 A1 too: MFM_CRC_SYNC is their CRC */
		from = trk_len;
		put(MFM_IDAM, 1);
		put((uint8_t)cyl, 1);
		put((uint8_t)head, 1);
		put((uint8_t)r, 1);
		put(MFM_SIZE_512, 1);
		put_crc(from);
		put(0x4E, 22); /* gap 2 */
		put(0x00, 12);
		put_sync();
		from = trk_len;
		put(MFM_DAM, 1);
		for (unsigned int i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
			put(pattern((uint32_t)block, i), 1);
		}
		put_crc(from);
		put(0x4E, gap3);
	}
	zassert_true(trk_len <= len, "track of %zu bytes longer than %zu", trk_len, len);
	put(0x4E, len - trk_len); /* gap 4b up to the index */
}

/* MFM: a clock 1 between two data 0s; A1 marks drop one clock */
static void encode_track(void)
{
	unsigned int prev = 0;

	for (size_t i = 0; i < trk_len; i++) {
		uint16_t w = 0;

		for (int b = 7; b >= 0; b--) {
			unsigned int d = (trk[i] >> b) & 1U;
			unsigned int c = !(prev | d);

			w = (uint16_t)((w << 2) | (c << 1) | d);
			prev = d;
		}
		if (trk_sync[i]) {
			zassert_equal(w, 0x44A9, "A1 cells");
			w = SYNC_CELLS;
		}
		cells[2 * i] = (uint8_t)(w >> 8);
		cells[2 * i + 1] = (uint8_t)w;
	}
}

static unsigned int cell(size_t bit)
{
	bit %= trk_len * 16U; /* the track goes round */
	return (cells[bit / 8] >> (7 - bit % 8)) & 1U;
}

/* Data bits of 8 cells pairs from bit position pos */
static uint8_t byte_at(size_t pos)
{
	uint8_t v = 0;

	for (int b = 0; b < 8; b++) {
		v = (uint8_t)((v << 1) | cell(pos + 2U * b + 1U));
	}
	return v;
}

/* A sync mark in the 16 cells from bit position pos */
static bool sync_at(size_t pos)
{
	uint16_t w = 0;

	for (int k = 0; k < 16; k++) {
		w = (uint16_t)((w << 1) | cell(pos + k));
	}
	return w == SYNC_CELLS;
}

struct found {
	unsigned int ids, data_ok, bad_ids;
	uint32_t seen; /* sector bit map */
};

/*
 * Read one revolution and a bit from cell start, like the ISM: look for
 * three sync marks, then take the mark byte and the field after it.
 */
static void read_track(enum floppy_format fmt, unsigned int cyl, unsigned int head, size_t start,
		       struct found *f)
{
	size_t total = trk_len * 16U;
	size_t end = start + total + 700U * 16U;
	uint8_t buf[1 + FLOPPY_BLOCK_SIZE + 2];
	uint16_t sr = 0;
	unsigned int syncs;
	int want_data = -1;

	memset(f, 0, sizeof(*f));
	for (size_t pos = start; pos < end; pos++) {
		sr = (uint16_t)((sr << 1) | cell(pos));
		if (sr != SYNC_CELLS) {
			continue;
		}
		syncs = 1;
		while (syncs < 3 && sync_at(pos + 1)) {
			pos += 16;
			syncs++;
		}
		if (syncs < 3) {
			continue;
		}
		pos++; /* first cell after the marks */
		buf[0] = byte_at(pos);
		if (buf[0] == MFM_IDAM) {
			struct mfm_id id;
			struct floppy_probe p = {
				.superdrive = true, .two_sided = true, .mfm = &id,
			};

			for (int i = 1; i < 7; i++) {
				buf[i] = byte_at(pos + 16U * i);
			}
			want_data = -1;
			if (mfm_id_check(buf, &id) != 0) {
				f->bad_ids++;
			} else {
				f->ids++;
				/*
				 * An ID alone tells 1440K only from sectors 10-18;
				 * a 1440K disk is found from the HD media sense
				 */
				zassert_equal(floppy_detect(&p),
					      id.sector > 9 ? FLOPPY_FMT_MFM1440K
							    : FLOPPY_FMT_MFM720K);
				p.hd_media = fmt == FLOPPY_FMT_MFM1440K;
				zassert_equal(floppy_detect(&p), fmt, "format from ID + density");
				zassert_true(id.cyl == cyl && id.head == head);
				want_data = id.sector;
			}
			pos += 7U * 16U - 1U;
		} else if (buf[0] == MFM_DAM && want_data > 0) {
			int32_t block = floppy_chs_to_block(fmt, cyl, head, want_data);

			for (int i = 1; i < (int)sizeof(buf); i++) {
				buf[i] = byte_at(pos + 16U * i);
			}
			zassert_equal(mfm_data_check(buf), 0, "data CRC of sector %d", want_data);
			for (unsigned int i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
				zassert_equal(buf[1 + i], pattern((uint32_t)block, i));
			}
			if (!(f->seen & BIT(want_data))) {
				f->data_ok++;
			}
			f->seen |= BIT(want_data);
			want_data = -1;
			pos += sizeof(buf) * 16U - 1U;
		}
		sr = 0;
	}
}

static void check_format(enum floppy_format fmt)
{
	static const unsigned int cyls[] = { 0, 1, 40, 79 };
	unsigned int n = floppy_track_sectors(fmt, 0);

	for (unsigned int c = 0; c < ARRAY_SIZE(cyls); c++) {
		for (unsigned int h = 0; h < 2; h++) {
			struct found f;

			build_track(fmt, cyls[c], h);
			encode_track();
			/* from the index, and from the middle of a sector's data */
			for (size_t start = 0; start < 2; start++) {
				size_t at = start ? trk_len * 16U / 3U + 5U : 0;

				read_track(fmt, cyls[c], h, at, &f);
				zassert_equal(f.data_ok, n, "cyl %u head %u: %u of %u sectors",
					      cyls[c], h, f.data_ok, n);
				zassert_equal(f.seen, BIT_MASK(n) << 1);
				zassert_equal(f.bad_ids, 0);
			}
		}
	}
}

ZTEST(mfm_tracks, test_720k_tracks)
{
	check_format(FLOPPY_FMT_MFM720K);
}

ZTEST(mfm_tracks, test_1440k_tracks)
{
	check_format(FLOPPY_FMT_MFM1440K);
}

ZTEST(mfm_tracks, test_720k_bad_id_crc)
{
	struct found f;
	size_t id = 0;

	build_track(FLOPPY_FMT_MFM720K, 12, 1);
	/* spoil the sector number of the third ID field */
	for (size_t i = 0, k = 0; i + 3 < trk_len; i++) {
		if (trk_sync[i] && trk[i + 3] == MFM_IDAM && ++k == 3) {
			id = i + 3;
			break;
		}
	}
	zassert_true(id > 0);
	trk[id + 3] ^= 0x04;
	encode_track();
	read_track(FLOPPY_FMT_MFM720K, 12, 1, 0, &f);
	zassert_equal(f.bad_ids, 1);
	zassert_equal(f.data_ok, 8);
	zassert_false(f.seen & BIT(3));
}

ZTEST(mfm_tracks, test_720k_block_map)
{
	/* 9 sectors per side, side 0 then side 1, cylinder by cylinder */
	struct floppy_chs chs;
	uint32_t block = 0;

	for (unsigned int c = 0; c < FLOPPY_TRACKS; c++) {
		for (unsigned int h = 0; h < 2; h++) {
			for (unsigned int r = 1; r <= 9; r++, block++) {
				zassert_equal(floppy_chs_to_block(FLOPPY_FMT_MFM720K, c, h, r),
					      (int32_t)block);
				zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM720K, block, &chs),
					      0);
				zassert_true(chs.track == c && chs.side == h && chs.sector == r);
			}
		}
	}
	zassert_equal(block, floppy_format_blocks(FLOPPY_FMT_MFM720K));
	zassert_equal(floppy_block_to_chs(FLOPPY_FMT_MFM720K, block, &chs), -EINVAL);
	zassert_true(floppy_chs_to_block(FLOPPY_FMT_MFM720K, 0, 0, 10) < 0);
}

ZTEST(mfm_tracks, test_detect_rules)
{
	struct gcr_addr g2 = { .format = GCR_FORMAT_2SIDE };
	struct gcr_addr g1 = { .format = GCR_FORMAT_1SIDE };
	struct mfm_id dd = { .cyl = 0, .head = 0, .sector = 1, .size = MFM_SIZE_512 };
	struct mfm_id dd9 = { .cyl = 79, .head = 1, .sector = 9, .size = MFM_SIZE_512 };
	struct mfm_id hd = { .cyl = 0, .head = 0, .sector = 18, .size = MFM_SIZE_512 };
	struct mfm_id k1 = { .cyl = 0, .head = 0, .sector = 1, .size = 3 };
	struct mfm_id s0 = { .cyl = 0, .head = 0, .sector = 0, .size = MFM_SIZE_512 };
	struct mfm_id s19 = { .cyl = 0, .head = 0, .sector = 19, .size = MFM_SIZE_512 };
	struct mfm_id c80 = { .cyl = 80, .head = 0, .sector = 1, .size = MFM_SIZE_512 };
	struct mfm_id h2 = { .cyl = 0, .head = 2, .sector = 1, .size = MFM_SIZE_512 };
	struct floppy_probe p;

#define DETECT(...) (p = (struct floppy_probe){ __VA_ARGS__ }, floppy_detect(&p))
	/* SuperDrive */
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .hd_media = true),
		      FLOPPY_FMT_MFM1440K);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .gcr = &g2),
		      FLOPPY_FMT_GCR800K);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .gcr = &g1),
		      FLOPPY_FMT_GCR400K);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &dd),
		      FLOPPY_FMT_MFM720K);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &dd9),
		      FLOPPY_FMT_MFM720K);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &hd),
		      FLOPPY_FMT_MFM1440K);
	/* a GCR address field wins over an MFM ID on DD media */
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .gcr = &g2, .mfm = &dd),
		      FLOPPY_FMT_GCR800K);
	/* MFM IDs that are not a Mac/PC 720K or 1440K disk */
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &k1), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &s0), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &s19), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &c80), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true, .mfm = &h2), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.superdrive = true, .two_sided = true), FLOPPY_FMT_NONE);
	/* 800K drive: GCR only, no density sense */
	zassert_equal(DETECT(.two_sided = true, .gcr = &g2), FLOPPY_FMT_GCR800K);
	zassert_equal(DETECT(.two_sided = true, .gcr = &g1), FLOPPY_FMT_GCR400K);
	zassert_equal(DETECT(.two_sided = true, .hd_media = true), FLOPPY_FMT_NONE);
	zassert_equal(DETECT(.two_sided = true, .mfm = &dd), FLOPPY_FMT_NONE);
	/* 400K drive: one head, an 800K disk reads as its first side only */
	zassert_equal(DETECT(.gcr = &g2), FLOPPY_FMT_GCR400K);
#undef DETECT
}
