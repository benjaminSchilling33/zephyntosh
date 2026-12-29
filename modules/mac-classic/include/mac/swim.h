/*
 * SWIM / IWM floppy disk driver for the Macintosh SE (FDHD) / Classic
 * (drivers/disk/disk_swim.c, compatible "apple,mac-swim").
 *
 * The driver owns the internal drive(s): drive 0 is selected with VIA
 * PA4 (DriveSel) low, drive 1 with PA4 high (the second internal drive of
 * an SE; on the Classic only one of them answers). The external drive
 * port is not used.
 *
 * Disks: 400K/800K GCR (IWM register set, 6&2 GCR, zoned speed) on any
 * drive; 720K/1440K MFM (ISM register set) on a SuperDrive. The format is
 * found when the disk is first used: high-density media -> 1440K MFM, else
 * a GCR address field on track 0 (format byte: 400K or 800K), else (on a
 * SuperDrive) an MFM ID field -> 720K.
 *
 * Reads go through a one-track cache: a read of a block that is not
 * cached reads every sector of its track side as it passes under the head
 * (about one revolution) and decodes them afterwards. Writes are
 * write-through, one block at a time, and update the cache.
 *
 * Interrupts are locked while the driver looks for and reads sectors: the
 * 68000 has no time for interrupt handlers while it polls the disk (a byte
 * every 16 us). A track read locks them for 100 ms, longer while wanted
 * sectors keep coming, at most 230 ms (one revolution and a bit), and
 * decodes the sectors afterwards with interrupts on. The system timer
 * catches up the ticks it missed (drivers/timer/mac_via_timer.c); typed
 * keys wait in the ADB keyboard.
 *
 * All functions sleep (motor spin-up, seeks) and must not be called from
 * an ISR. They serialise on a mutex. Errors: -ENODEV no drive, -ENXIO no
 * disk, -ENOTSUP unknown format, -EROFS write-protected (or writes
 * disabled), -EINVAL bad block range, -EIO the sector could not be read
 * or written after retries, -ETIMEDOUT the drive did not get ready.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_SWIM_H_
#define MAC_SWIM_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <mac/floppy.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SWIM_DRIVES 2

enum swim_drive_type {
	SWIM_DRIVE_NONE = 0,
	SWIM_DRIVE_400K,       /* single-sided GCR drive */
	SWIM_DRIVE_800K,       /* double-sided GCR drive */
	SWIM_DRIVE_SUPERDRIVE, /* FDHD: GCR and MFM */
};

struct swim_drive_status {
	enum swim_drive_type type;
	bool disk_in;
	bool write_protected;
	bool hd_media;           /* SuperDrive: high-density disk inserted */
	bool motor_on;
	enum floppy_format format; /* FLOPPY_FMT_NONE until known */
	int16_t track;           /* head position, -1 unknown */
};

struct swim_stats {
	uint32_t sectors_read;   /* sectors decoded from the disk */
	uint32_t sectors_written;
	uint32_t track_reads;    /* track (side) reads into the cache */
	uint32_t cache_hits;     /* blocks served from the cache */
	uint32_t retries;        /* extra revolutions / sector rewrites */
	uint32_t crc_errors;     /* checksum / CRC errors seen */
	uint32_t seek_errors;    /* wrong track found, recalibrated */
	uint32_t errors;         /* operations that failed */
	uint32_t changes;        /* disk insertions and ejections seen */
};

struct swim_status {
	bool is_swim;            /* SWIM (ISM available), else plain IWM */
	bool ism_selected;       /* ISM register set currently selected */
	uint8_t drive;           /* selected drive */
	struct swim_drive_status drv[SWIM_DRIVES];
	struct swim_stats stats;
};

/* Look at the drives (sense lines; no motor) and copy the state. */
int swim_get_status(const struct device *dev, struct swim_status *st);

/* Select the drive used by the other calls (0 or 1). -ENODEV if absent. */
int swim_select_drive(const struct device *dev, unsigned int drive);

/* Find (or return the known) format of the disk in the selected drive. */
int swim_get_format(const struct device *dev, enum floppy_format *fmt);

/* Read count 512-byte blocks. */
int swim_read(const struct device *dev, uint32_t block, uint32_t count, void *buf);

/* Write count 512-byte blocks (CONFIG_SWIM_FLOPPY_WRITE). */
int swim_write(const struct device *dev, uint32_t block, uint32_t count, const void *buf);

/* Eject the disk of the selected drive. */
int swim_eject(const struct device *dev);

/*
 * Number of disk changes seen so far (insertions and ejections, on any
 * drive): a mounted file system is stale once this changes.
 */
uint32_t swim_media_generation(const struct device *dev);

/*
 * Called from the driver's work queue thread once for each disk insertion
 * (disk_in true) or removal seen on a drive, whether the poll, a read or
 * swim_eject() noticed it first; within about poll-ms. The callback may
 * call the driver (it holds no driver lock).
 */
typedef void (*swim_change_cb_t)(const struct device *dev, unsigned int drive, bool disk_in,
				 void *user);

/* Set (or with NULL clear) the one change callback. */
int swim_set_change_callback(const struct device *dev, swim_change_cb_t cb, void *user);

/* Turn the motor off now (it also goes off by itself after motor-off-ms). */
int swim_motor_off(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* MAC_SWIM_H_ */
