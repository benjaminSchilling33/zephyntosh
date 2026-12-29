/*
 * Shell commands for the SWIM floppy driver (<mac/swim.h>):
 *
 *   floppy status              controller, drives, disk, statistics
 *   floppy drive [0|1]         show / select the drive
 *   floppy eject
 *   floppy read <blk> [n]      hex dump of n blocks (default 1)
 *   floppy sum <blk> [n]       CRC-32 of n blocks, time and speed
 *   floppy fill <blk> [n] [b]  overwrite n blocks with byte b (destructive)
 *   floppy mount | umount      look at / forget the file system
 *   floppy ls [path]           list a folder (HFS, or FAT at /FLOPPY:)
 *   floppy cat <file>          print a file
 *
 * HFS disks are read with the built-in read-only reader (<mac/hfs.h>),
 * FAT disks through Zephyr's file system API (CONFIG_SWIM_FLOPPY_FATFS).
 * The file system is mounted on first use and unmounted when the disk is
 * ejected or taken out (driver change callback, from its work queue:
 * fs_lock serialises that with the commands).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <mac/floppy.h>
#include <mac/hfs.h>
#include <mac/swim.h>

#if defined(CONFIG_SWIM_FLOPPY_FATFS)
#include <ff.h>
#include <zephyr/fs/fs.h>
#endif
#if defined(CONFIG_SHELL_BACKEND_MAC)
#include <mac/shell_mac.h>
#endif

#define SWIM_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(apple_mac_swim)

/* Most blocks one `floppy read` dumps (the screen holds about two) */
#define READ_MAX 8

enum fs_kind {
	FSK_NONE,
	FSK_HFS,
	FSK_FAT,
};

static struct {
	enum fs_kind kind;
	uint32_t generation; /* swim_media_generation() at mount time */
	struct hfs_vol hfs;
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	FATFS fat;
	struct fs_mount_t mnt;
#endif
} fsys;

static K_MUTEX_DEFINE(fs_lock);
static uint8_t blk[FLOPPY_BLOCK_SIZE];

static const struct device *swim_dev(const struct shell *sh)
{
	const struct device *dev = DEVICE_DT_GET(SWIM_NODE);

	if (!device_is_ready(dev)) {
		shell_error(sh, "no floppy controller");
		return NULL;
	}
	return dev;
}

static const char *err_text(int err)
{
	switch (err) {
	case -ENODEV:
		return "no drive";
	case -ENXIO:
		return "no disk";
	case -ENOTSUP:
		return "unknown disk format";
	case -EROFS:
		return "write-protected";
	case -EINVAL:
		return "bad block number";
	case -ETIMEDOUT:
		return "drive not ready";
	case -ENOENT:
		return "not found";
	case -ENOTDIR:
		return "not a folder";
	case -EISDIR:
		return "is a folder";
	default:
		return "I/O error";
	}
}

static int report(const struct shell *sh, int err)
{
	if (err < 0) {
		shell_error(sh, "floppy: %s (%d)", err_text(err), err);
	}
	return err < 0 ? err : 0;
}

static int parse_u32(const struct shell *sh, const char *s, uint32_t *v)
{
	char *end;
	unsigned long x = strtoul(s, &end, 0);

	if (*s == '\0' || *end != '\0') {
		shell_error(sh, "bad number: %s", s);
		return -EINVAL;
	}
	*v = (uint32_t)x;
	return 0;
}

/* <blk> [n]: argv[1], argv[2] */
static int parse_range(const struct shell *sh, size_t argc, char **argv, uint32_t *b,
		       uint32_t *n)
{
	*n = 1;
	if (parse_u32(sh, argv[1], b) != 0 || (argc > 2 && parse_u32(sh, argv[2], n) != 0)) {
		return -EINVAL;
	}
	if (*n == 0) {
		shell_error(sh, "count must be at least 1");
		return -EINVAL;
	}
	return 0;
}

static const char *drive_type_name(enum swim_drive_type t)
{
	switch (t) {
	case SWIM_DRIVE_400K:
		return "400K";
	case SWIM_DRIVE_800K:
		return "800K";
	case SWIM_DRIVE_SUPERDRIVE:
		return "SuperDrive";
	default:
		return "none";
	}
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	struct swim_status st;
	enum floppy_format fmt;
	int err;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (dev == NULL) {
		return -ENODEV;
	}
	/* look at the disk of the selected drive first (format, write protect) */
	err = swim_get_format(dev, &fmt);
	swim_get_status(dev, &st);
	shell_print(sh, "controller %s (%s), drive %u selected", st.is_swim ? "SWIM" : "IWM",
		    st.ism_selected ? "ISM" : "IWM mode", st.drive);
	for (unsigned int i = 0; i < SWIM_DRIVES; i++) {
		const struct swim_drive_status *v = &st.drv[i];

		if (v->type == SWIM_DRIVE_NONE) {
			shell_print(sh, "drive %u: none", i);
			continue;
		}
		shell_print(sh, "drive %u: %s, %s%s%s, format %s, motor %s, track %d", i,
			    drive_type_name(v->type), v->disk_in ? "disk in" : "no disk",
			    v->disk_in && v->hd_media ? " (HD)" : "",
			    v->disk_in && v->write_protected ? " (locked)" : "",
			    floppy_format_name(v->format), v->motor_on ? "on" : "off", v->track);
	}
	if (err == 0) {
		shell_print(sh, "disk: %s, %u blocks", floppy_format_name(fmt),
			    floppy_format_blocks(fmt));
	} else {
		shell_print(sh, "disk: %s", err_text(err));
	}
	shell_print(sh, "read %u sectors (%u tracks, %u cached), wrote %u", st.stats.sectors_read,
		    st.stats.track_reads, st.stats.cache_hits, st.stats.sectors_written);
	shell_print(sh, "retries %u crc %u seek %u errors %u changes %u", st.stats.retries,
		    st.stats.crc_errors, st.stats.seek_errors, st.stats.errors,
		    st.stats.changes);
	return 0;
}

static void fs_forget(void)
{
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	if (fsys.kind == FSK_FAT) {
		(void)fs_unmount(&fsys.mnt);
	}
#endif
	fsys.kind = FSK_NONE;
}

/* Driver change callback: a disk went in or out, the mount is stale. */
static void on_disk_change(const struct device *dev, unsigned int drive, bool disk_in, void *user)
{
	const struct shell *sh = NULL;

	ARG_UNUSED(dev);
	ARG_UNUSED(disk_in);
	ARG_UNUSED(user);
#if defined(CONFIG_SHELL_BACKEND_MAC)
	if (!shell_mac_suspended()) {
		sh = shell_backend_mac_get_ptr();
	}
#endif
	k_mutex_lock(&fs_lock, K_FOREVER);
	if (fsys.kind != FSK_NONE && sh != NULL) {
		if (fsys.kind == FSK_HFS) {
			shell_info(sh, "floppy: HFS \"%s\" unmounted (drive %u changed)",
				   fsys.hfs.name, drive);
		} else {
			shell_info(sh, "floppy: FAT at /%s: unmounted (drive %u changed)",
				   DT_PROP(SWIM_NODE, disk_name), drive);
		}
	}
	fs_forget();
	k_mutex_unlock(&fs_lock);
}

static int swim_shell_init(void)
{
	const struct device *dev = DEVICE_DT_GET(SWIM_NODE);

	if (device_is_ready(dev)) {
		(void)swim_set_change_callback(dev, on_disk_change, NULL);
	}
	return 0;
}

SYS_INIT(swim_shell_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

static int cmd_drive(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	struct swim_status st;
	uint32_t n;

	if (dev == NULL) {
		return -ENODEV;
	}
	if (argc > 1) {
		if (parse_u32(sh, argv[1], &n) != 0) {
			return -EINVAL;
		}
		swim_get_status(dev, &st);
		if (report(sh, swim_select_drive(dev, n)) != 0) {
			return -ENODEV;
		}
		if (n != st.drive) {
			fs_forget();
		}
	}
	swim_get_status(dev, &st);
	shell_print(sh, "drive %u", st.drive);
	return 0;
}

static int cmd_eject(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (dev == NULL) {
		return -ENODEV;
	}
	fs_forget();
	if (report(sh, swim_eject(dev)) == 0) {
		shell_print(sh, "ejected");
	}
	return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	uint32_t b, n;
	int err;

	if (dev == NULL || parse_range(sh, argc, argv, &b, &n) != 0) {
		return -EINVAL;
	}
	if (n > READ_MAX) {
		shell_error(sh, "at most %d blocks", READ_MAX);
		return -EINVAL;
	}
	for (uint32_t i = 0; i < n; i++) {
		err = swim_read(dev, b + i, 1, blk);
		if (err) {
			return report(sh, err);
		}
		shell_print(sh, "block %u:", b + i);
		shell_hexdump(sh, blk, sizeof(blk));
	}
	return 0;
}

static void print_speed(const struct shell *sh, const char *what, uint32_t n, int64_t ms)
{
	uint32_t bps = ms > 0 ? (uint32_t)((uint64_t)n * FLOPPY_BLOCK_SIZE * 1000U / ms) : 0;

	shell_print(sh, "%s %u blocks in %u ms, %u.%u KB/s", what, n, (uint32_t)ms, bps / 1024U,
		    (bps % 1024U) * 10U / 1024U);
}

static int cmd_sum(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	uint32_t b, n, crc = 0;
	int64_t t_read = 0, t0;
	int err;

	if (dev == NULL || parse_range(sh, argc, argv, &b, &n) != 0) {
		return -EINVAL;
	}
	for (uint32_t i = 0; i < n; i++) {
		t0 = k_uptime_get();
		err = swim_read(dev, b + i, 1, blk);
		t_read += k_uptime_get() - t0;
		if (err) {
			shell_error(sh, "block %u:", b + i);
			return report(sh, err);
		}
		crc = crc32_ieee_update(crc, blk, sizeof(blk));
	}
	shell_print(sh, "crc32 %08x", crc);
	/* the time of the reads alone (the CRC takes a while on the 68000) */
	print_speed(sh, "read", n, t_read);
	return 0;
}

static int cmd_fill(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	uint32_t b, n, v = 0xA5;
	int64_t t0;
	int err;

	if (dev == NULL || parse_range(sh, argc, argv, &b, &n) != 0 ||
	    (argc > 3 && parse_u32(sh, argv[3], &v) != 0)) {
		return -EINVAL;
	}
	fs_forget();
	memset(blk, (int)(v & 0xFF), sizeof(blk));
	t0 = k_uptime_get();
	for (uint32_t i = 0; i < n; i++) {
		err = swim_write(dev, b + i, 1, blk);
		if (err) {
			shell_error(sh, "block %u:", b + i);
			return report(sh, err);
		}
	}
	print_speed(sh, "wrote", n, k_uptime_get() - t0);
	return 0;
}

static int hfs_cb_read(void *ctx, uint32_t block, uint32_t count, void *buf)
{
	return swim_read(ctx, block, count, buf);
}

/* Mount the disk (again, after a disk change); 0 or an error. */
static int fs_ensure(const struct shell *sh, const struct device *dev)
{
	enum floppy_format fmt;
	int err;

	if (fsys.kind != FSK_NONE && fsys.generation == swim_media_generation(dev)) {
		return 0;
	}
	fs_forget();
	err = swim_get_format(dev, &fmt);
	if (err) {
		return report(sh, err);
	}
	fsys.generation = swim_media_generation(dev);
	if (hfs_mount(&fsys.hfs, hfs_cb_read, (void *)dev) == 0) {
		fsys.kind = FSK_HFS;
		return 0;
	}
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	fsys.mnt.type = FS_FATFS;
	fsys.mnt.mnt_point = "/" DT_PROP(SWIM_NODE, disk_name) ":";
	fsys.mnt.fs_data = &fsys.fat;
	fsys.mnt.flags = FS_MOUNT_FLAG_NO_FORMAT;
	err = fs_mount(&fsys.mnt);
	if (err == 0) {
		fsys.kind = FSK_FAT;
		return 0;
	}
#endif
	shell_error(sh, "floppy: no HFS%s file system", IS_ENABLED(CONFIG_SWIM_FLOPPY_FATFS) ?
							     " or FAT" : "");
	return -EINVAL;
}

static int cmd_mount(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	int err;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (dev == NULL) {
		return -ENODEV;
	}
	err = fs_ensure(sh, dev);
	if (err) {
		return err;
	}
	if (fsys.kind == FSK_HFS) {
		shell_print(sh, "HFS \"%s\": %u files, %u folders, %u of %u KB free",
			    fsys.hfs.name, fsys.hfs.files, fsys.hfs.dirs,
			    (uint32_t)fsys.hfs.free_blocks * fsys.hfs.alloc_size / 1024U,
			    (uint32_t)fsys.hfs.alloc_blocks * fsys.hfs.alloc_size / 1024U);
	}
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	if (fsys.kind == FSK_FAT) {
		struct fs_statvfs sv;

		if (fs_statvfs(fsys.mnt.mnt_point, &sv) == 0) {
			shell_print(sh, "FAT, mounted at %s, %u of %u KB free", fsys.mnt.mnt_point,
				    (uint32_t)(sv.f_bfree * sv.f_frsize / 1024U),
				    (uint32_t)(sv.f_blocks * sv.f_frsize / 1024U));
		} else {
			shell_print(sh, "FAT, mounted at %s", fsys.mnt.mnt_point);
		}
	}
#endif
	return 0;
}

static int cmd_umount(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(sh);
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	fs_forget();
	return 0;
}

static int hfs_ls_cb(const struct hfs_dirent *e, void *arg)
{
	const struct shell *sh = arg;

	if (e->is_dir) {
		shell_print(sh, "  %-31s  <dir>  %u items", e->name, e->valence);
	} else {
		shell_print(sh, "  %-31s %7u  %s/%s", e->name, e->size, e->type, e->creator);
	}
	return 0;
}

#if defined(CONFIG_SWIM_FLOPPY_FATFS)
static void fat_path(char *out, size_t len, const char *path)
{
	while (*path == '/') {
		path++;
	}
	snprintf(out, len, "%s/%s", fsys.mnt.mnt_point, path);
}
#endif

static int cmd_ls(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	const char *path = argc > 1 ? argv[1] : "/";
	int err;

	if (dev == NULL) {
		return -ENODEV;
	}
	err = fs_ensure(sh, dev);
	if (err) {
		return err;
	}
	if (fsys.kind == FSK_HFS) {
		struct hfs_dirent e;

		err = hfs_lookup(&fsys.hfs, path, &e);
		if (err == 0 && !e.is_dir) {
			return hfs_ls_cb(&e, (void *)sh);
		}
		if (err == 0) {
			shell_print(sh, "%s:", fsys.hfs.name);
			err = hfs_readdir(&fsys.hfs, e.cnid, hfs_ls_cb, (void *)sh);
		}
		return report(sh, err);
	}
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	{
		static struct fs_dirent de;
		struct fs_dir_t dir;
		char p[96];

		fat_path(p, sizeof(p), path);
		fs_dir_t_init(&dir);
		err = fs_opendir(&dir, p);
		if (err) {
			return report(sh, err);
		}
		shell_print(sh, "%s", p);
		while (fs_readdir(&dir, &de) == 0 && de.name[0] != '\0') {
			if (de.type == FS_DIR_ENTRY_DIR) {
				shell_print(sh, "  %-31s  <dir>", de.name);
			} else {
				shell_print(sh, "  %-31s %7u", de.name, (uint32_t)de.size);
			}
		}
		(void)fs_closedir(&dir);
	}
#endif
	return 0;
}

/* Print a chunk of a file: CR (Mac) and LF end lines, others become '.' */
static void print_text(const struct shell *sh, uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] == '\r') {
			p[i] = '\n';
		} else if (p[i] != '\n' && p[i] != '\t' && (p[i] < 0x20 || p[i] > 0x7E)) {
			p[i] = '.';
		}
	}
	shell_fprintf(sh, SHELL_NORMAL, "%.*s", (int)n, (const char *)p);
}

static int cat_hfs(const struct shell *sh, const char *path, uint32_t *total)
{
	struct hfs_dirent e;
	int err, n;

	err = hfs_lookup(&fsys.hfs, path, &e);
	if (err) {
		return err;
	}
	for (;;) {
		n = hfs_read(&fsys.hfs, &e, *total, blk, sizeof(blk));
		if (n <= 0) {
			return n;
		}
		print_text(sh, blk, (size_t)n);
		*total += (uint32_t)n;
	}
}

#if defined(CONFIG_SWIM_FLOPPY_FATFS)
static int cat_fat(const struct shell *sh, const char *path, uint32_t *total)
{
	struct fs_file_t f;
	char p[96];
	ssize_t r;
	int err;

	fat_path(p, sizeof(p), path);
	fs_file_t_init(&f);
	err = fs_open(&f, p, FS_O_READ);
	if (err) {
		return err;
	}
	for (;;) {
		r = fs_read(&f, blk, sizeof(blk));
		if (r <= 0) {
			break;
		}
		print_text(sh, blk, (size_t)r);
		*total += (uint32_t)r;
	}
	(void)fs_close(&f);
	return (int)r;
}
#endif

static int cmd_cat(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = swim_dev(sh);
	uint32_t total = 0;
	int err;

	ARG_UNUSED(argc);
	if (dev == NULL) {
		return -ENODEV;
	}
	err = fs_ensure(sh, dev);
	if (err) {
		return err;
	}
	if (fsys.kind == FSK_HFS) {
		err = cat_hfs(sh, argv[1], &total);
	}
#if defined(CONFIG_SWIM_FLOPPY_FATFS)
	if (fsys.kind == FSK_FAT) {
		err = cat_fat(sh, argv[1], &total);
	}
#endif
	if (err) {
		return report(sh, err);
	}
	/* blk holds the end of the file (CR already turned into LF) */
	if (total > 0 && blk[(total - 1) % sizeof(blk)] != '\n') {
		shell_print(sh, "");
	}
	shell_print(sh, "(%u bytes)", total);
	return 0;
}

/* The commands that use fsys run with fs_lock held */
#define FS_LOCKED(fn)                                                                      \
	static int fn##_locked(const struct shell *sh, size_t argc, char **argv)          \
	{                                                                                  \
		int ret;                                                                   \
                                                                                           \
		k_mutex_lock(&fs_lock, K_FOREVER);                                         \
		ret = fn(sh, argc, argv);                                                  \
		k_mutex_unlock(&fs_lock);                                                  \
		return ret;                                                                \
	}

FS_LOCKED(cmd_drive)
FS_LOCKED(cmd_eject)
FS_LOCKED(cmd_mount)
FS_LOCKED(cmd_umount)
FS_LOCKED(cmd_ls)
FS_LOCKED(cmd_cat)

SHELL_STATIC_SUBCMD_SET_CREATE(sub_floppy,
	SHELL_CMD(status, NULL, "Controller, drives and disk", cmd_status),
	SHELL_CMD_ARG(drive, NULL, "[0|1]  Show / select the drive", cmd_drive_locked, 1, 1),
	SHELL_CMD(eject, NULL, "Eject the disk", cmd_eject_locked),
	SHELL_CMD_ARG(read, NULL, "<block> [count]  Hex dump of blocks", cmd_read, 2, 1),
	SHELL_CMD_ARG(sum, NULL, "<block> [count]  CRC-32 and read speed", cmd_sum, 2, 1),
	SHELL_CMD_ARG(fill, NULL, "<block> [count] [byte]  Overwrite blocks (destructive)",
		      cmd_fill, 2, 2),
	SHELL_CMD(mount, NULL, "Look at the file system (HFS / FAT)", cmd_mount_locked),
	SHELL_CMD(umount, NULL, "Forget the file system", cmd_umount_locked),
	SHELL_CMD_ARG(ls, NULL, "[path]  List a folder", cmd_ls_locked, 1, 1),
	SHELL_CMD_ARG(cat, NULL, "<file>  Print a file", cmd_cat_locked, 2, 0),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(floppy, &sub_floppy, "Floppy disk (SWIM)", NULL);
