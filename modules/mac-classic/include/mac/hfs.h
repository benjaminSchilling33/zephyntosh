/*
 * Minimal read-only HFS (Mac OS Standard) reader for floppy disks.
 *
 * Portable code (lib/floppy/hfs.c): blocks come from a callback, no OS
 * calls; unit-tested on native_sim/qemu with images made by
 * tests/common/mkhfs.py.
 *
 * Supported: the master directory block (volume name, sizes), the catalog
 * B-tree (any depth: leaf nodes are walked through their forward links
 * from the first leaf), folders and files, the data fork of a file in its
 * first three extents (the extents-overflow file is not read: a file with
 * more fragments returns -ENOTSUP past the third extent). Names are Mac
 * Roman Pascal strings, compared case-insensitively for ASCII letters.
 * Paths use '/' or ':' as separators, relative to the root folder.
 *
 * Not supported: HFS+ (or the HFS wrapper of an HFS+ volume), resource
 * forks, writing.
 *
 * Layout reference: Inside Macintosh: Files, chapter 2 "Data Organization
 * on Volumes".
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_HFS_H_
#define MAC_HFS_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HFS_BLOCK_SIZE  512
#define HFS_MDB_BLOCK   2      /* master directory block */
#define HFS_SIGNATURE   0x4244 /* "BD" */
#define HFS_ROOT_CNID   2      /* CNID of the root folder */
#define HFS_ROOT_PARENT 1      /* parent CNID of the root folder */
#define HFS_NAME_MAX    31     /* longest file name */

/* Read `count` 512-byte blocks starting at `block`. 0 or a negative errno. */
typedef int (*hfs_read_fn)(void *ctx, uint32_t block, uint32_t count, void *buf);

struct hfs_extent {
	uint16_t start; /* first allocation block */
	uint16_t count; /* number of allocation blocks */
};

struct hfs_vol {
	hfs_read_fn read;
	void *ctx;
	char name[28];            /* volume name, NUL-terminated */
	uint32_t alloc_size;      /* bytes per allocation block (multiple of 512) */
	uint16_t alloc_start;     /* 512-byte block of allocation block 0 */
	uint16_t alloc_blocks;    /* number of allocation blocks */
	uint16_t free_blocks;     /* free allocation blocks */
	uint32_t files;           /* files on the volume */
	uint32_t dirs;            /* folders on the volume (without the root) */
	uint32_t cat_size;        /* catalog file size in bytes */
	struct hfs_extent cat_ext[3];
	uint16_t node_size;       /* catalog node size (512 on HFS) */
	uint32_t first_leaf;      /* catalog node of the first leaf */
	uint8_t node[HFS_BLOCK_SIZE]; /* node buffer */
};

struct hfs_dirent {
	char name[HFS_NAME_MAX + 1]; /* NUL-terminated (Mac Roman) */
	bool is_dir;
	uint32_t cnid;      /* file or folder ID */
	uint32_t parent;    /* CNID of the folder holding it */
	uint32_t size;      /* data fork length in bytes (files) */
	uint32_t rsrc_size; /* resource fork length in bytes (files) */
	uint16_t valence;   /* number of items (folders) */
	char type[5];       /* file type, e.g. "TEXT" (files) */
	char creator[5];    /* file creator (files) */
	uint32_t mtime;     /* seconds since 1904-01-01 */
	struct hfs_extent ext[3]; /* data fork extents (files) */
};

/*
 * Read the master directory block and the catalog header.
 * Returns 0, -EINVAL if it is not an HFS volume (wrong signature, an HFS+
 * wrapper or a bad catalog), or the error of the read callback.
 */
int hfs_mount(struct hfs_vol *vol, hfs_read_fn read, void *ctx);

/*
 * Look up a path ("" or "/" is the root folder). Returns 0 and fills
 * `ent`, -ENOENT if a component is missing, -ENOTDIR if a component
 * before the last is a file, -ENAMETOOLONG for a component longer than 31
 * characters, or a read error.
 */
int hfs_lookup(struct hfs_vol *vol, const char *path, struct hfs_dirent *ent);

/*
 * Call cb for every file and folder in the folder `dir_cnid`, in catalog
 * (name) order. cb returns 0 to go on, anything else stops the walk and is
 * returned. Returns 0, -ENOENT if there is no such folder entry in the
 * catalog, or a read error.
 */
int hfs_readdir(struct hfs_vol *vol, uint32_t dir_cnid,
		int (*cb)(const struct hfs_dirent *ent, void *arg), void *arg);

/*
 * Read up to len bytes of the data fork of a file from offset. Returns the
 * number of bytes read (0 at or past the end), -EISDIR for a folder,
 * -ENOTSUP past the third extent, or a read error. buf needs no alignment.
 */
int hfs_read(struct hfs_vol *vol, const struct hfs_dirent *file, uint32_t offset, void *buf,
	     uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* MAC_HFS_H_ */
