/*
 * Unit tests of the MFM helpers (<mac/floppy.h>): CRC-CCITT, ID and data
 * field checks.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <mac/floppy.h>

ZTEST_SUITE(mfm, NULL, NULL, NULL, NULL, NULL);

static void put_crc(uint8_t *buf, size_t n)
{
	uint16_t crc = mfm_crc16(MFM_CRC_SYNC, buf, n);

	buf[n] = (uint8_t)(crc >> 8);
	buf[n + 1] = (uint8_t)crc;
}

ZTEST(mfm, test_crc_known_values)
{
	static const uint8_t sync[3] = { 0xA1, 0xA1, 0xA1 };
	static const uint8_t check[9] = "123456789";

	zassert_equal(mfm_crc16(MFM_CRC_PRESET, sync, 3), MFM_CRC_SYNC);
	/* CRC-16/CCITT-FALSE check value */
	zassert_equal(mfm_crc16(0xFFFF, check, 9), 0x29B1);
	zassert_equal(mfm_crc16(0x1234, check, 0), 0x1234);
}

ZTEST(mfm, test_id_field)
{
	uint8_t id[7] = { MFM_IDAM, 79, 1, 18, MFM_SIZE_512 };
	struct mfm_id out;

	put_crc(id, 5);
	zassert_equal(mfm_id_check(id, &out), 0);
	zassert_true(out.cyl == 79 && out.head == 1 && out.sector == 18 &&
		     out.size == MFM_SIZE_512);
	id[3] ^= 0x01;
	zassert_equal(mfm_id_check(id, &out), -EBADMSG);
	id[0] = MFM_DAM;
	zassert_equal(mfm_id_check(id, &out), -EILSEQ);
}

ZTEST(mfm, test_data_field)
{
	static uint8_t buf[1 + FLOPPY_BLOCK_SIZE + 2];

	buf[0] = MFM_DAM;
	for (int i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
		buf[1 + i] = (uint8_t)(i ^ 0x5A);
	}
	put_crc(buf, 1 + FLOPPY_BLOCK_SIZE);
	zassert_equal(mfm_data_check(buf), 0);
	buf[200] ^= 0x80;
	zassert_equal(mfm_data_check(buf), -EBADMSG);
	buf[200] ^= 0x80;
	buf[0] = MFM_IDAM;
	zassert_equal(mfm_data_check(buf), -EILSEQ);
}
