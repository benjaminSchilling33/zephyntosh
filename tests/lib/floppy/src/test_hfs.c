/*
 * Unit tests of the read-only HFS reader (<mac/hfs.h>) on a 64K volume made
 * by tests/common/floppy_images.py (TEST_FILES: README.TXT, HELLO.TXT,
 * DATA.BIN, DOCS/NOTE.TXT; the catalog spans two leaf nodes and an index
 * node).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>
#include <mac/hfs.h>

static const uint8_t image[] = {
#include "hfs64.img.inc"
};

static struct hfs_vol vol;
static int reads;

static int img_read(void *ctx, uint32_t block, uint32_t count, void *buf)
{
	const uint8_t *img = ctx;

	if ((block + count) * HFS_BLOCK_SIZE > sizeof(image)) {
		return -EIO;
	}
	memcpy(buf, img + block * HFS_BLOCK_SIZE, count * HFS_BLOCK_SIZE);
	reads++;
	return 0;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	zassert_equal(hfs_mount(&vol, img_read, (void *)image), 0);
}

ZTEST_SUITE(hfs, NULL, NULL, before, NULL, NULL);

ZTEST(hfs, test_mount)
{
	zassert_str_equal(vol.name, "Zephyr Test");
	zassert_equal(vol.alloc_size, 512);
	zassert_equal(vol.files, 4);
	zassert_equal(vol.dirs, 1);
	zassert_true(vol.alloc_blocks > 100);
	zassert_true(vol.free_blocks < vol.alloc_blocks);
}

ZTEST(hfs, test_not_hfs)
{
	static uint8_t blank[4 * HFS_BLOCK_SIZE];
	struct hfs_vol v;

	zassert_equal(hfs_mount(&v, img_read, blank), -EINVAL);
}

ZTEST(hfs, test_read_error_is_returned)
{
	struct hfs_vol v;

	zassert_equal(hfs_mount(&v, img_read, (void *)image), 0);
	v.cat_ext[0].start = 0xFFF0; /* catalog past the end of the image */
	struct hfs_dirent e;

	zassert_equal(hfs_lookup(&v, "README.TXT", &e), -EIO);
}

struct listing {
	char names[8][HFS_NAME_MAX + 1];
	bool dir[8];
	int n;
};

static int collect(const struct hfs_dirent *e, void *arg)
{
	struct listing *l = arg;

	if (l->n < 8) {
		strcpy(l->names[l->n], e->name);
		l->dir[l->n] = e->is_dir;
		l->n++;
	}
	return 0;
}

ZTEST(hfs, test_readdir_root_in_name_order)
{
	struct listing l = { 0 };

	zassert_equal(hfs_readdir(&vol, HFS_ROOT_CNID, collect, &l), 0);
	zassert_equal(l.n, 4);
	zassert_str_equal(l.names[0], "DATA.BIN");
	zassert_str_equal(l.names[1], "DOCS");
	zassert_true(l.dir[1]);
	zassert_str_equal(l.names[2], "HELLO.TXT");
	zassert_str_equal(l.names[3], "README.TXT");
	zassert_false(l.dir[3]);
}

static int stop_at_two(const struct hfs_dirent *e, void *arg)
{
	int *n = arg;

	ARG_UNUSED(e);
	return ++(*n) == 2 ? 42 : 0;
}

ZTEST(hfs, test_readdir_stops_and_errors)
{
	int n = 0;
	struct listing l = { 0 };

	zassert_equal(hfs_readdir(&vol, HFS_ROOT_CNID, stop_at_two, &n), 42);
	zassert_equal(n, 2);
	zassert_equal(hfs_readdir(&vol, 12345, collect, &l), -ENOENT);
}

ZTEST(hfs, test_lookup)
{
	struct hfs_dirent e, d;

	zassert_equal(hfs_lookup(&vol, "", &e), 0);
	zassert_true(e.is_dir);
	zassert_equal(e.cnid, HFS_ROOT_CNID);
	zassert_str_equal(e.name, "Zephyr Test");
	zassert_equal(e.valence, 4);

	zassert_equal(hfs_lookup(&vol, "/readme.txt", &e), 0);
	zassert_false(e.is_dir);
	zassert_str_equal(e.name, "README.TXT");
	zassert_str_equal(e.type, "TEXT");
	zassert_str_equal(e.creator, "ttxt");
	zassert_equal(e.parent, HFS_ROOT_CNID);
	zassert_equal(e.size, 52);

	zassert_equal(hfs_lookup(&vol, "DOCS", &d), 0);
	zassert_true(d.is_dir);
	zassert_equal(d.valence, 1);
	zassert_equal(hfs_lookup(&vol, "docs/Note.txt", &e), 0);
	zassert_equal(e.parent, d.cnid);
	zassert_equal(hfs_lookup(&vol, ":DOCS:NOTE.TXT", &e), 0);
	zassert_equal(hfs_lookup(&vol, "DOCS/", &e), 0);
	zassert_true(e.is_dir);
}

ZTEST(hfs, test_lookup_errors)
{
	struct hfs_dirent e;

	zassert_equal(hfs_lookup(&vol, "NOPE.TXT", &e), -ENOENT);
	zassert_equal(hfs_lookup(&vol, "DOCS/NOPE", &e), -ENOENT);
	zassert_equal(hfs_lookup(&vol, "README.TXT/x", &e), -ENOTDIR);
	zassert_equal(hfs_lookup(&vol, "0123456789012345678901234567890123", &e),
		      -ENAMETOOLONG);
}

ZTEST(hfs, test_read_files)
{
	static uint8_t buf[6000];
	struct hfs_dirent e;
	int n;

	zassert_equal(hfs_lookup(&vol, "HELLO.TXT", &e), 0);
	n = hfs_read(&vol, &e, 0, buf, sizeof(buf));
	zassert_equal(n, 69);
	zassert_mem_equal(buf, "Hello from the floppy!\nHello from the floppy!\n", 46);

	zassert_equal(hfs_lookup(&vol, "DATA.BIN", &e), 0);
	zassert_equal(e.size, 5000);
	memset(buf, 0, sizeof(buf));
	n = hfs_read(&vol, &e, 0, buf, sizeof(buf));
	zassert_equal(n, 5000);
	for (int i = 0; i < 5000; i++) {
		zassert_equal(buf[i], (uint8_t)(i * 7 + 3), "byte %d", i);
	}
	/* Across a block boundary, and at/after the end */
	n = hfs_read(&vol, &e, 500, buf, 30);
	zassert_equal(n, 30);
	for (int i = 0; i < 30; i++) {
		zassert_equal(buf[i], (uint8_t)((500 + i) * 7 + 3));
	}
	zassert_equal(hfs_read(&vol, &e, 4990, buf, 100), 10);
	zassert_equal(hfs_read(&vol, &e, 5000, buf, 100), 0);

	zassert_equal(hfs_lookup(&vol, "DOCS", &e), 0);
	zassert_equal(hfs_read(&vol, &e, 0, buf, 10), -EISDIR);
}

ZTEST(hfs, test_fragmented_file_past_three_extents)
{
	struct hfs_dirent e;
	static uint8_t buf[600];

	zassert_equal(hfs_lookup(&vol, "DATA.BIN", &e), 0);
	/* Pretend the file has only one block in its extents */
	e.ext[0].count = 1;
	e.ext[1].count = 0;
	e.ext[2].count = 0;
	zassert_equal(hfs_read(&vol, &e, 0, buf, 600), 512);
	zassert_equal(hfs_read(&vol, &e, 512, buf, 10), -ENOTSUP);
}
