/*
 * Minimal read-only HFS reader (<mac/hfs.h>). Portable, no OS calls.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <string.h>

#include <mac/hfs.h>

/* Master directory block offsets */
#define MDB_SIG       0
#define MDB_LSMOD     6
#define MDB_NMFLS     12
#define MDB_NMALBLKS  18
#define MDB_ALBLKSIZ  20
#define MDB_ALBLST    28
#define MDB_FREEBKS   34
#define MDB_VN        36
#define MDB_FILCNT    84
#define MDB_DIRCNT    88
#define MDB_EMBEDSIG  124
#define MDB_CTFLSIZE  146
#define MDB_CTEXTREC  150

/* B-tree node descriptor */
#define ND_FLINK      0
#define ND_TYPE       8
#define ND_NRECS      10
#define ND_SIZE       14
#define ND_TYPE_LEAF  0xFF
#define ND_TYPE_HEAD  0x01

/* B-tree header record (at ND_SIZE in node 0) */
#define BTH_FNODE     10
#define BTH_NODESIZE  18
#define BTH_NNODES    22

/* Catalog record types */
#define CDR_DIR       1
#define CDR_FILE      2

static inline uint16_t be16(const uint8_t *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static inline uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void get_extents(const uint8_t *p, struct hfs_extent ext[3])
{
	for (int i = 0; i < 3; i++) {
		ext[i].start = be16(p + 4 * i);
		ext[i].count = be16(p + 4 * i + 2);
	}
}

/*
 * Map a byte offset in a fork (first three extents) to a 512-byte disk
 * block. -ENOTSUP if the offset is past the extents.
 */
static int64_t fork_block(const struct hfs_vol *vol, const struct hfs_extent ext[3],
			  uint32_t offset)
{
	uint32_t ab = offset / vol->alloc_size;
	uint32_t within = (offset % vol->alloc_size) / HFS_BLOCK_SIZE;

	for (int i = 0; i < 3; i++) {
		if (ab < ext[i].count) {
			return (int64_t)vol->alloc_start +
			       (int64_t)(ext[i].start + ab) * (vol->alloc_size / HFS_BLOCK_SIZE) +
			       within;
		}
		ab -= ext[i].count;
	}
	return -ENOTSUP;
}

static int read_node(struct hfs_vol *vol, uint32_t node)
{
	int64_t blk = fork_block(vol, vol->cat_ext, node * (uint32_t)vol->node_size);

	if (blk < 0) {
		return (int)blk;
	}
	return vol->read(vol->ctx, (uint32_t)blk, 1, vol->node);
}

static void pstr_copy(char *dst, size_t dstsize, const uint8_t *pstr)
{
	size_t n = pstr[0];

	if (n > dstsize - 1) {
		n = dstsize - 1;
	}
	memcpy(dst, pstr + 1, n);
	dst[n] = '\0';
}

static inline char fold(char c)
{
	return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

/* Case-insensitive (ASCII) compare of a C string of length n with a Pascal string. */
static bool name_eq(const char *name, size_t n, const uint8_t *pstr)
{
	if (pstr[0] != n) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (fold(name[i]) != fold((char)pstr[1 + i])) {
			return false;
		}
	}
	return true;
}

int hfs_mount(struct hfs_vol *vol, hfs_read_fn read, void *ctx)
{
	uint8_t *b = vol->node;
	int err;

	memset(vol, 0, sizeof(*vol));
	vol->read = read;
	vol->ctx = ctx;

	err = read(ctx, HFS_MDB_BLOCK, 1, b);
	if (err) {
		return err;
	}
	if (be16(b + MDB_SIG) != HFS_SIGNATURE || be16(b + MDB_EMBEDSIG) == 0x482B) {
		return -EINVAL; /* not HFS, or the wrapper of an HFS+ volume */
	}
	pstr_copy(vol->name, sizeof(vol->name), b + MDB_VN);
	vol->alloc_blocks = be16(b + MDB_NMALBLKS);
	vol->alloc_size = be32(b + MDB_ALBLKSIZ);
	vol->alloc_start = be16(b + MDB_ALBLST);
	vol->free_blocks = be16(b + MDB_FREEBKS);
	vol->files = be32(b + MDB_FILCNT);
	vol->dirs = be32(b + MDB_DIRCNT);
	vol->cat_size = be32(b + MDB_CTFLSIZE);
	get_extents(b + MDB_CTEXTREC, vol->cat_ext);
	if (vol->alloc_size == 0 || vol->alloc_size % HFS_BLOCK_SIZE != 0) {
		return -EINVAL;
	}

	/* Catalog header node: node 0 is at the start of the catalog file */
	vol->node_size = HFS_BLOCK_SIZE;
	err = read_node(vol, 0);
	if (err) {
		return err;
	}
	if (b[ND_TYPE] != ND_TYPE_HEAD || be16(b + ND_SIZE + BTH_NODESIZE) != HFS_BLOCK_SIZE) {
		return -EINVAL;
	}
	vol->first_leaf = be32(b + ND_SIZE + BTH_FNODE);
	return 0;
}

/*
 * Walk every leaf record of the catalog. cb gets the parent CNID and name
 * of the key and the record data; a non-zero return stops the walk.
 */
typedef int (*leaf_cb)(uint32_t parent, const uint8_t *name, const uint8_t *rec, void *arg);

static int walk_leaves(struct hfs_vol *vol, leaf_cb cb, void *arg)
{
	uint32_t node = vol->first_leaf;
	uint32_t limit = vol->cat_size / vol->node_size + 1;

	while (node != 0) {
		const uint8_t *b = vol->node;
		uint16_t nrecs;
		int err;

		if (limit-- == 0) {
			return -EINVAL; /* the forward links loop */
		}
		err = read_node(vol, node);
		if (err) {
			return err;
		}
		if (b[ND_TYPE] != ND_TYPE_LEAF) {
			return -EINVAL;
		}
		nrecs = be16(b + ND_NRECS);
		for (uint16_t i = 0; i < nrecs; i++) {
			uint16_t off = be16(b + vol->node_size - 2 * (i + 1));
			uint8_t keylen;
			uint16_t data;

			if (off < ND_SIZE || off + 8 > vol->node_size) {
				return -EINVAL;
			}
			keylen = b[off];
			/* Record data follows the key, word aligned */
			data = (uint16_t)((off + 1 + keylen + 1) & ~1U);
			if (keylen < 6 || data + 2 > vol->node_size ||
			    b[off + 6] > HFS_NAME_MAX) {
				continue;
			}
			err = cb(be32(b + off + 2), b + off + 6, b + data, arg);
			if (err) {
				return err;
			}
		}
		node = be32(b + ND_FLINK);
	}
	return 0;
}

static bool fill_dirent(struct hfs_dirent *e, uint32_t parent, const uint8_t *name,
			const uint8_t *rec)
{
	memset(e, 0, sizeof(*e));
	pstr_copy(e->name, sizeof(e->name), name);
	e->parent = parent;
	switch (rec[0]) {
	case CDR_DIR:
		e->is_dir = true;
		e->valence = be16(rec + 4);
		e->cnid = be32(rec + 6);
		e->mtime = be32(rec + 14);
		return true;
	case CDR_FILE:
		memcpy(e->type, rec + 4, 4);
		memcpy(e->creator, rec + 8, 4);
		e->cnid = be32(rec + 20);
		e->size = be32(rec + 26);
		e->rsrc_size = be32(rec + 36);
		e->mtime = be32(rec + 48);
		get_extents(rec + 74, e->ext);
		return true;
	default:
		return false; /* thread records */
	}
}

struct find_arg {
	uint32_t parent;
	const char *name; /* NULL: any folder record (the root's parent has one) */
	size_t len;
	struct hfs_dirent *ent;
};

static int find_cb(uint32_t parent, const uint8_t *name, const uint8_t *rec, void *arg)
{
	struct find_arg *f = arg;

	if (parent != f->parent || (rec[0] != CDR_DIR && rec[0] != CDR_FILE)) {
		return 0;
	}
	if (f->name != NULL ? !name_eq(f->name, f->len, name) : rec[0] != CDR_DIR) {
		return 0;
	}
	fill_dirent(f->ent, parent, name, rec);
	return 1;
}

int hfs_lookup(struct hfs_vol *vol, const char *path, struct hfs_dirent *ent)
{
	struct find_arg f = { .parent = HFS_ROOT_PARENT, .name = NULL, .ent = ent };
	int err;

	/* The root folder: the one folder record whose parent is 1 */
	err = walk_leaves(vol, find_cb, &f);
	if (err < 0) {
		return err;
	}
	if (err == 0) {
		return -ENOENT;
	}

	while (*path != '\0') {
		const char *end;

		while (*path == '/' || *path == ':') {
			path++;
		}
		if (*path == '\0') {
			break;
		}
		if (!ent->is_dir) {
			return -ENOTDIR;
		}
		end = path;
		while (*end != '\0' && *end != '/' && *end != ':') {
			end++;
		}
		if ((size_t)(end - path) > HFS_NAME_MAX) {
			return -ENAMETOOLONG;
		}
		f.parent = ent->cnid;
		f.name = path;
		f.len = (size_t)(end - path);
		err = walk_leaves(vol, find_cb, &f);
		if (err < 0) {
			return err;
		}
		if (err == 0) {
			return -ENOENT;
		}
		path = end;
	}
	return 0;
}

struct readdir_arg {
	uint32_t dir;
	int (*cb)(const struct hfs_dirent *ent, void *arg);
	void *arg;
	struct hfs_dirent ent;
	bool seen_dir;
};

static int readdir_cb(uint32_t parent, const uint8_t *name, const uint8_t *rec, void *arg)
{
	struct readdir_arg *r = arg;

	/* The folder's own record (key: its parent + name) shows that it exists */
	if (rec[0] == CDR_DIR && be32(rec + 6) == r->dir) {
		r->seen_dir = true;
	}
	if (parent != r->dir || !fill_dirent(&r->ent, parent, name, rec)) {
		return 0;
	}
	return r->cb(&r->ent, r->arg);
}

int hfs_readdir(struct hfs_vol *vol, uint32_t dir_cnid,
		int (*cb)(const struct hfs_dirent *ent, void *arg), void *arg)
{
	struct readdir_arg r = { .dir = dir_cnid, .cb = cb, .arg = arg };
	int err = walk_leaves(vol, readdir_cb, &r);

	if (err == 0 && !r.seen_dir) {
		return -ENOENT;
	}
	return err;
}

int hfs_read(struct hfs_vol *vol, const struct hfs_dirent *file, uint32_t offset, void *buf,
	     uint32_t len)
{
	uint8_t *out = buf;
	uint32_t done = 0;

	if (file->is_dir) {
		return -EISDIR;
	}
	if (offset >= file->size) {
		return 0;
	}
	if (len > file->size - offset) {
		len = file->size - offset;
	}
	while (done < len) {
		uint32_t pos = offset + done;
		uint32_t in = pos % HFS_BLOCK_SIZE;
		uint32_t n = HFS_BLOCK_SIZE - in;
		int64_t blk = fork_block(vol, file->ext, pos);
		int err;

		if (blk < 0) {
			return done > 0 ? (int)done : (int)blk;
		}
		if (n > len - done) {
			n = len - done;
		}
		err = vol->read(vol->ctx, (uint32_t)blk, 1, vol->node);
		if (err) {
			return err;
		}
		memcpy(out + done, vol->node + in, n);
		done += n;
	}
	return (int)done;
}
