/*
 * SWIM / IWM floppy disk driver for the Macintosh SE (FDHD) / Classic.
 * API and behaviour: <mac/swim.h>; binding: apple,mac-swim.
 *
 * Register access (Guide to the Macintosh Family Hardware; SWIM Chip
 * User's Reference; the annotated SE FDHD Sony driver in mac_rom):
 *
 * IWM register set: 16 state addresses base + n * 0x200 (any access flips
 * a line): CA0 (ph0), CA1 (ph1), CA2 (ph2), LSTRB (ph3) low/high, motor
 * (drive enable) off/on, internal/external drive, Q6 low/high, Q7
 * low/high. Q6/Q7 select what a read returns: data (Q6=0 Q7=0), status
 * (Q6=1 Q7=0: bit 7 SENSE, 5 enabled, 0-4 mode), handshake (Q6=0 Q7=1:
 * bit 7 write buffer free, 6 no underrun); with Q6=Q7=1 a write goes to
 * the mode register (drive disabled) or the write buffer (enabled).
 * Mode $17: latch, asynchronous, no 1 s motor timer, 2 us bit cells at
 * the SE's 15.67 MHz FCLK. GCR bytes are read by polling the data
 * register until bit 7 is set (one every 16 us).
 *
 * ISM register set (SWIM only; four writes $57 $17 $57 $57 to the IWM
 * mode register select it, a wZeroes write with bit 6 goes back): write
 * registers at n = 0..7 (data, mark, CRC/IWM config, parameters, phase,
 * setup, mode clear, mode set), read registers at n = 8..15 (data, mark,
 * error, parameters, phase, setup, mode, handshake). MFM bytes come
 * through a 2-byte FIFO (handshake bit 7: a byte is there / room for one).
 *
 * Drive registers are addressed by CA2 CA1 CA0 and SEL (VIA PA5); the
 * sense line answers for the addressed register, an LSTRB pulse executes
 * the addressed command. The DR_ and DC_ values below are
 * CA2 << 3 | CA1 << 2 | CA0 << 1 | SEL.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT apple_mac_swim

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/disk.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

#include <mac/floppy.h>
#include <mac/swim.h>
#include <mac/via.h>

LOG_MODULE_REGISTER(swim_floppy, CONFIG_SWIM_FLOPPY_LOG_LEVEL);

#if defined(CONFIG_SWIM_FLOPPY_ANNOUNCE)
#include <zephyr/shell/shell.h>
#if defined(CONFIG_SHELL_BACKEND_MAC)
#include <mac/shell_mac.h>
#endif
#include <mac/hfs.h>
#endif

/* IWM state addresses */
#define PH0L   0
#define PH0H   1
#define PH1L   2
#define PH1H   3
#define PH2L   4
#define PH2H   5
#define PH3L   6
#define PH3H   7
#define MTROFF 8
#define MTRON  9
#define INTDRV 10
#define EXTDRV 11
#define Q6L    12
#define Q6H    13
#define Q7L    14
#define Q7H    15

#define IWM_MODE      0x17
#define IWM_ST_ENABLE 0x20
#define IWM_ST_SENSE  0x80
#define IWM_HS_READY  0x80
#define IWM_HS_NOUNDR 0x40

/* ISM registers */
#define W_DATA      0
#define W_MARK      1
#define W_CRC       2 /* ACTION = 0: IWM configuration */
#define W_PARAM     3
#define W_PHASE     4
#define W_SETUP     5
#define W_ZEROES    6
#define W_ONES      7
#define R_DATA      8
#define R_MARK      9
#define R_ERROR     10
#define R_PARAM     11
#define R_PHASE     12
#define R_SETUP     13
#define R_STATUS    14
#define R_HANDSHAKE 15

#define MODE_CLRFIFO 0x01
#define MODE_DRV1    0x02
#define MODE_DRV2    0x04
#define MODE_ACTION  0x08
#define MODE_WRITE   0x10
#define MODE_MOTOR   0x80

#define HS_SENSE 0x08
#define HS_EMPTY 0x40 /* write mode: FIFO empty */
#define HS_ONE   0x80

#define ISM_SETUP 0x20 /* IBM drive (RDDATA/WRDATA pulses), MFM, no timer */

/* Drive sense registers */
#define DR_CISTN      0x1 /* 0 = disk in place */
#define DR_STEP       0x2 /* 0 = head stepping */
#define DR_WRTPRT     0x3 /* 0 = write protected */
#define DR_MOTORON    0x4 /* 0 = motor on */
#define DR_TK0        0x5 /* 0 = head at track 0 */
#define DR_RDDATA0    0x8 /* lower head (GCR) */
#define DR_SUPERDRIVE 0xA /* 1 = SuperDrive */
#define DR_MFM        0xB /* SuperDrive: 1 = MFM mode */
#define DR_SIDES      0xC /* 1 = two-sided drive */
#define DR_READY      0xD /* 0 = ready */
#define DR_INSTALLED  0xE /* 0 = drive connected */
#define DR_HD         0xF /* SuperDrive: 0 = high-density disk */

/* Drive commands (address, then LSTRB pulse) */
#define DC_TRACKUP  0x0
#define DC_TRACKDN  0x8
#define DC_STEP     0x2
#define DC_MFMMODE  0x3
#define DC_MOTORON  0x4
#define DC_GCRMODE  0xB
#define DC_MOTOROFF 0xC
#define DC_EJECT    0xE

/* VIA port A */
#define VIA_PA_DRIVESEL 0x10
#define VIA_PA_SEL      0x20

/*
 * ISM parameter RAM for MFM at the 15.67 MHz FCLK, byte 0 first (the
 * values the SE FDHD ROM loads: Min, Mult, SSL, SSS, SLL, SLS, RPT, CSLS,
 * LSL, LSS, LLL, LLS, Late/Norm, Time0, Early/Norm, Time1).
 */
static const uint8_t ism_params[16] = {
	(15 - 3) * 2, 65, (25 - 2) * 2, (25 - 2) * 2, (14 - 2) * 2, (14 - 2) * 2,
	(15 - 2) * 2 + 1, (15 - 2) * 2 + 1, (25 - 2) * 2 + 1, (25 - 2) * 2 + 1,
	(14 - 2) * 2 + 1, (14 - 2) * 2 + 1, 0x97, (15 - 2) * 2 + 1, 0x57, (31 - 2) * 2 + 1,
};

/* Polls of a data/handshake register before a byte counts as missing */
#define BYTE_POLLS       400
/* Bytes after an address field before its data mark must have come */
#define DATA_MARK_WINDOW 48
/* Time to read every sector of a track side (several revolutions) */
#define TRACK_TIMEOUT_MS 900
#define READY_TIMEOUT_MS 1000
#define TRACK_ATTEMPTS   3
#define WRITE_ATTEMPTS   3

struct swim_config {
	mem_addr_t base;
	const char *disk_name;
	uint32_t motor_off_ms;
	uint32_t poll_ms;
};

struct swim_drive {
	enum swim_drive_type type;
	bool disk_in;
	bool wp;
	bool hd;
	bool motor;
	enum floppy_format fmt;
	uint8_t gcr_format; /* GCR format byte of the address fields */
	int16_t track;
};

struct swim_data {
	const struct device *dev;
	struct k_mutex lock;
	bool probed;
	bool is_swim;
	bool ism; /* ISM register set selected */
	uint8_t cur;
	struct swim_drive drv[SWIM_DRIVES];
	struct swim_stats stats;
	uint32_t generation;
	int64_t last_io;

	/* Track cache */
	bool cache_ok;
	uint8_t cache_drive, cache_track, cache_side;
	uint32_t cache_valid; /* sector bit map (GCR sector n / MFM n + 1) */
	uint8_t cache[FLOPPY_MAX_SECTORS * FLOPPY_BLOCK_SIZE];
	uint8_t mfm_crc[FLOPPY_MAX_SECTORS][2];
	uint8_t mfm_id_raw[FLOPPY_MAX_SECTORS][6];
	uint8_t gcr_addr_raw[12][GCR_ADDR_NIBBLES];
	uint8_t gcr_raw[12][GCR_DATA_NIBBLES];
#if defined(CONFIG_SWIM_FLOPPY_WRITE)
	uint8_t wbuf[6 + 4 + GCR_DATA_NIBBLES + 4];
#endif

	struct k_work_q wq;
	struct k_work_delayable poll_work;
	bool reported_in[SWIM_DRIVES]; /* disk state last reported (callback, screen) */
	swim_change_cb_t change_cb;
	void *change_user;
#if defined(CONFIG_DISK_ACCESS)
	struct disk_info disk;
#endif
};

K_THREAD_STACK_DEFINE(swim_stack, CONFIG_SWIM_FLOPPY_THREAD_STACK_SIZE);

/* ---- register access ---- */

static inline volatile uint8_t *reg_addr(const struct device *dev, unsigned int n)
{
	const struct swim_config *cfg = dev->config;

	return (volatile uint8_t *)(cfg->base + ((mem_addr_t)n << 9));
}

static inline uint8_t rd(const struct device *dev, unsigned int n)
{
	return *reg_addr(dev, n);
}

static inline void wr(const struct device *dev, unsigned int n, uint8_t v)
{
	*reg_addr(dev, n) = v;
}

static void set_sel(bool high)
{
	mac_via_update(MAC_VIA_ORA, VIA_PA_SEL, high ? VIA_PA_SEL : 0);
}

/* Address a drive register: CA2..CA0 and SEL */
static void drv_addr(const struct device *dev, uint8_t r)
{
	struct swim_data *d = dev->data;

	if (d->ism) {
		/* CA0 = CA1 = 1 while SEL changes */
		wr(dev, W_PHASE, 0xF3);
		set_sel(r & 1);
		wr(dev, W_PHASE, 0xF0 | ((r & 8) ? 4 : 0) | ((r & 4) ? 2 : 0) | ((r & 2) ? 1 : 0));
	} else {
		(void)rd(dev, PH0H);
		(void)rd(dev, PH1H);
		(void)rd(dev, (r & 8) ? PH2H : PH2L);
		set_sel(r & 1);
		if (!(r & 2)) {
			(void)rd(dev, PH0L);
		}
		if (!(r & 4)) {
			(void)rd(dev, PH1L);
		}
	}
}

static bool drv_sense_now(const struct device *dev)
{
	struct swim_data *d = dev->data;
	uint8_t v;

	if (d->ism) {
		return (rd(dev, R_HANDSHAKE) & HS_SENSE) != 0;
	}
	(void)rd(dev, Q6H);
	v = rd(dev, Q7L); /* status register */
	(void)rd(dev, Q6L);
	return (v & IWM_ST_SENSE) != 0;
}

static bool drv_sense(const struct device *dev, uint8_t r)
{
	drv_addr(dev, r);
	return drv_sense_now(dev);
}

static void drv_cmd(const struct device *dev, uint8_t c)
{
	struct swim_data *d = dev->data;
	unsigned int key;

	drv_addr(dev, c);
	key = irq_lock();
	if (d->ism) {
		uint8_t p = rd(dev, R_PHASE) | 0xF8;

		wr(dev, W_PHASE, p);
		wr(dev, W_PHASE, p & ~0x08);
	} else {
		(void)rd(dev, PH3H);
		(void)rd(dev, PH3L);
	}
	irq_unlock(key);
}

/* Enable (/ENBL) the selected internal drive */
static void drv_enable(const struct device *dev)
{
	struct swim_data *d = dev->data;

	mac_via_update(MAC_VIA_ORA, VIA_PA_DRIVESEL, d->cur ? VIA_PA_DRIVESEL : 0);
	if (d->ism) {
		wr(dev, W_ZEROES, MODE_DRV2);
		wr(dev, W_ONES, MODE_MOTOR | MODE_DRV1);
	} else {
		(void)rd(dev, INTDRV);
		(void)rd(dev, MTRON);
	}
}

static void drv_disable(const struct device *dev)
{
	struct swim_data *d = dev->data;

	if (d->ism) {
		wr(dev, W_ZEROES, MODE_MOTOR | MODE_DRV1 | MODE_DRV2);
	} else {
		(void)rd(dev, MTROFF);
	}
}

/* ---- register set switching ---- */

/* Write the IWM mode register ($17); the drive must be disabled. */
static int iwm_set_mode(const struct device *dev)
{
	int64_t end = k_uptime_get() + 1500;
	uint8_t st;

	for (;;) {
		(void)rd(dev, MTROFF);
		(void)rd(dev, Q6H);
		st = rd(dev, Q7L) & 0x3F;
		if (!(st & IWM_ST_ENABLE)) {
			if (st == IWM_MODE) {
				break;
			}
			wr(dev, Q7H, IWM_MODE);
			(void)rd(dev, Q7L);
		} else {
			/* a 1 s motor timer still holds /ENBL */
			k_msleep(10);
		}
		if (k_uptime_get() > end) {
			(void)rd(dev, Q6L);
			return -ETIMEDOUT;
		}
	}
	(void)rd(dev, Q6L);
	return 0;
}

/* With the ISM set selected the phase register reads back what was written */
static bool ism_answers(const struct device *dev)
{
	static const uint8_t vals[3] = { 0xF5, 0xF6, 0xF7 };

	for (int i = 0; i < 3; i++) {
		wr(dev, W_PHASE, vals[i]);
		if (rd(dev, R_PHASE) != vals[i]) {
			return false;
		}
	}
	return true;
}

static void iwm_to_ism_sequence(const struct device *dev)
{
	unsigned int key = irq_lock();

	(void)rd(dev, Q7L);
	(void)rd(dev, MTROFF);
	(void)rd(dev, Q6H);
	wr(dev, Q7H, 0x57);
	wr(dev, Q7H, 0x17);
	wr(dev, Q7H, 0x57);
	wr(dev, Q7H, 0x57);
	irq_unlock(key);
}

static int to_iwm(const struct device *dev)
{
	struct swim_data *d = dev->data;

	if (d->ism) {
		wr(dev, W_ZEROES, 0xF8);
		(void)rd(dev, Q7L);
		(void)rd(dev, Q6L);
		d->ism = false;
	}
	return iwm_set_mode(dev);
}

static int to_ism(const struct device *dev)
{
	struct swim_data *d = dev->data;

	if (d->ism) {
		return 0;
	}
	if (!d->is_swim) {
		return -ENOTSUP;
	}
	for (int attempt = 0; attempt < 2; attempt++) {
		iwm_to_ism_sequence(dev);
		if (!ism_answers(dev)) {
			(void)rd(dev, Q7L);
			(void)iwm_set_mode(dev);
			continue;
		}
		d->ism = true;
		wr(dev, W_ZEROES, 0x38);
		wr(dev, W_CRC, 0xC0); /* IWM config: timer override, 16 MHz */
		wr(dev, W_SETUP, ISM_SETUP);
		for (int tries = 0; tries < 5; tries++) {
			bool ok = true;

			wr(dev, W_ZEROES, 0x38); /* resets the parameter counter */
			for (int i = 0; i < 16; i++) {
				wr(dev, W_PARAM, ism_params[i]);
			}
			wr(dev, W_ZEROES, 0x38);
			for (int i = 0; i < 16; i++) {
				if (rd(dev, R_PARAM) != ism_params[i]) {
					ok = false;
				}
			}
			if (ok && rd(dev, R_SETUP) == ISM_SETUP) {
				return 0;
			}
		}
		LOG_WRN("ISM parameter RAM does not read back");
		return 0;
	}
	return -EIO;
}

/* ---- drive state ---- */

static void probe_controller(const struct device *dev)
{
	struct swim_data *d = dev->data;

	/* VIA PA4 (DriveSel) and PA5 (SEL) are outputs */
	mac_via_update(MAC_VIA_DDRA, 0, VIA_PA_DRIVESEL | VIA_PA_SEL);
	d->ism = false;
	(void)rd(dev, INTDRV);
	(void)rd(dev, Q7L);
	(void)rd(dev, Q6L);
	if (iwm_set_mode(dev) != 0) {
		LOG_WRN("IWM mode register busy");
	}
	iwm_to_ism_sequence(dev);
	d->is_swim = ism_answers(dev);
	if (d->is_swim) {
		wr(dev, W_ZEROES, 0xF8);
	}
	(void)rd(dev, Q7L);
	(void)rd(dev, Q6L);
	(void)iwm_set_mode(dev);

	for (unsigned int i = 0; i < SWIM_DRIVES; i++) {
		struct swim_drive *v = &d->drv[i];

		d->cur = (uint8_t)i;
		drv_enable(dev);
		if (drv_sense(dev, DR_INSTALLED)) {
			v->type = SWIM_DRIVE_NONE;
		} else if (drv_sense(dev, DR_SUPERDRIVE) && d->is_swim) {
			v->type = SWIM_DRIVE_SUPERDRIVE;
		} else if (drv_sense(dev, DR_SIDES)) {
			v->type = SWIM_DRIVE_800K;
		} else {
			v->type = SWIM_DRIVE_400K;
		}
		if (v->type != SWIM_DRIVE_NONE) {
			v->disk_in = !drv_sense(dev, DR_CISTN);
			v->motor = !drv_sense(dev, DR_MOTORON);
		}
		v->track = -1;
		v->fmt = FLOPPY_FMT_NONE;
		drv_disable(dev);
	}
	d->cur = 0;
	if (d->drv[0].type == SWIM_DRIVE_NONE && d->drv[1].type != SWIM_DRIVE_NONE) {
		d->cur = 1;
	}
	/* prefer the drive with a disk */
	if (!d->drv[d->cur].disk_in && d->drv[d->cur ^ 1].disk_in) {
		d->cur ^= 1;
	}
	d->probed = true;
	LOG_INF("%s, drive 0: type %d, drive 1: type %d", d->is_swim ? "SWIM" : "IWM",
		d->drv[0].type, d->drv[1].type);
}

static int ensure_probed(const struct device *dev)
{
	struct swim_data *d = dev->data;

	if (!d->probed) {
		probe_controller(dev);
	}
	return d->drv[d->cur].type == SWIM_DRIVE_NONE ? -ENODEV : 0;
}

static void cache_drop(struct swim_data *d)
{
	d->cache_ok = false;
	d->cache_valid = 0;
}

static void forget_disk(struct swim_data *d, struct swim_drive *v)
{
	v->fmt = FLOPPY_FMT_NONE;
	v->track = -1;
	if (d->cache_drive == (uint8_t)(v - d->drv)) {
		cache_drop(d);
	}
}

/* Wait until the drive reports READY (or time out, as Mac OS does). */
static void wait_ready(const struct device *dev, int first_ms)
{
	int64_t end = k_uptime_get() + READY_TIMEOUT_MS;

	if (first_ms > 0) {
		k_msleep(first_ms);
	}
	while (drv_sense(dev, DR_READY)) {
		if (k_uptime_get() > end) {
			LOG_DBG("READY timeout");
			return;
		}
		k_msleep(5);
	}
}

/*
 * Select the register set and drive mode for the format (want_mfm), enable
 * the drive and spin it up. The caller holds the lock.
 */
static int power_up(const struct device *dev, bool want_mfm)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	bool changed = false;
	int err;

	if (want_mfm != d->ism) {
		drv_disable(dev);
		err = want_mfm ? to_ism(dev) : to_iwm(dev);
		if (err) {
			return err;
		}
	}
	drv_enable(dev);
	if (drv_sense(dev, DR_CISTN)) {
		v->disk_in = false;
		return -ENXIO;
	}
	if (v->type == SWIM_DRIVE_SUPERDRIVE && drv_sense(dev, DR_MFM) != want_mfm) {
		drv_cmd(dev, want_mfm ? DC_MFMMODE : DC_GCRMODE);
		changed = true;
	}
	if (drv_sense(dev, DR_MOTORON) || changed) {
		drv_cmd(dev, DC_MOTORON);
		wait_ready(dev, 75);
	}
	v->motor = true;
	d->last_io = k_uptime_get();
	return 0;
}

static void power_down(const struct device *dev)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];

	if (v->type == SWIM_DRIVE_NONE) {
		return;
	}
	drv_enable(dev);
	drv_cmd(dev, DC_MOTOROFF);
	drv_disable(dev);
	v->motor = false;
}

/* Wait for /STEP to go high again (a step done); old drives: a fixed time */
static void wait_step(const struct device *dev)
{
	int64_t end = k_uptime_get() + 15;

	while (!drv_sense(dev, DR_STEP)) {
		if (k_uptime_get() > end) {
			return;
		}
		k_busy_wait(200);
	}
}

static int recal(const struct device *dev)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];

	cache_drop(d);
	drv_cmd(dev, DC_TRACKDN);
	for (int i = 0; i < 90; i++) {
		if (!drv_sense(dev, DR_TK0)) {
			v->track = 0;
			wait_ready(dev, 0);
			return 0;
		}
		wait_step(dev);
		drv_cmd(dev, DC_STEP);
		k_busy_wait(500);
		wait_step(dev);
	}
	v->track = -1;
	return -EIO;
}

static int seek(const struct device *dev, unsigned int track)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	int n;

	if (v->track < 0) {
		int err = recal(dev);

		if (err) {
			return err;
		}
	}
	n = (int)track - v->track;
	if (n == 0) {
		return 0;
	}
	drv_cmd(dev, n > 0 ? DC_TRACKUP : DC_TRACKDN);
	for (int i = 0; i < (n < 0 ? -n : n); i++) {
		wait_step(dev);
		drv_cmd(dev, DC_STEP);
		k_busy_wait(500);
		wait_step(dev);
	}
	v->track = (int16_t)track;
	/* head settle (a SuperDrive's READY is not valid for 150 us) */
	wait_ready(dev, 1);
	return 0;
}

/* ---- disk timing ---- */

/*
 * The 68000 at 7.83 MHz runs about a dozen instructions in the 16 us one
 * disk byte takes (GCR, and MFM on 1440K disks). While a sector passes under
 * the head the loops therefore only poll and store: address fields are
 * compared raw with the expected nibbles / bytes; decoding, checksums and
 * CRCs wait until the track has been read. A deadline check costs about 600
 * cycles (k_cycle_get_32() reads the VIA timer; k_uptime_get() divides 64-bit
 * numbers and costs several thousand), so the loops look at the clock only
 * every DEADLINE_EVERY bytes or when no byte came.
 */
#define DEADLINE_EVERY 512U

static inline uint32_t deadline(uint32_t ms)
{
	return k_cycle_get_32() + ms * (uint32_t)(sys_clock_hw_cycles_per_sec() / 1000U);
}

static inline bool past(uint32_t end)
{
	return (int32_t)(k_cycle_get_32() - end) > 0;
}

/*
 * Interrupt handlers cost the 68000 too much time to poll the disk with
 * interrupts on (the ADB and timer handlers would take most of it), so
 * interrupts are locked while sectors are looked for and read, in bursts:
 * after BURST_MS a track read goes on as long as wanted sectors keep coming
 * (so that a whole track is usually read in one revolution), up to
 * BURST_MAX_MS (one 1440K revolution and a bit). Between two bursts the
 * interrupt handlers catch up, which takes a sector or two. The system
 * timer announces the ticks of a burst late, none are lost. The burst
 * deadline is checked after every sector and every DEADLINE_EVERY bytes:
 * this also reads the VIA cycle counter often enough (at least every
 * ~15 ms) for it not to miss its 84 ms wrap.
 */
#define BURST_MS     100
#define BURST_MAX_MS 230

/* The end of a burst of `ms` that starts now (not after `end`) */
static inline uint32_t burst_end(uint32_t end, uint32_t ms)
{
	uint32_t b = deadline(ms);

	return (int32_t)(b - end) > 0 ? end : b;
}

/* ---- GCR (IWM) sector reading ---- */

/* Next byte from the IWM data register; bit 7 clear = timed out */
static inline uint8_t iwm_byte(volatile uint8_t *dr)
{
	uint8_t b;
	uint16_t n = BYTE_POLLS;

	do {
		b = *dr;
	} while (!(b & 0x80) && --n);
	return b;
}

/* Raw nibbles an address field of this track side must have (track, side) */
struct gcr_expect {
	uint8_t trk;
	uint8_t side;
};

static void gcr_expect_init(struct gcr_expect *e, unsigned int track, unsigned int side)
{
	e->trk = gcr_enc_table[track & 0x3F];
	e->side = gcr_enc_table[((side & 1U) << 5) | (track >> 6)];
}

/*
 * Wait for D5 AA 96 and read the five address nibbles raw (interrupts
 * locked by the caller). Returns 0, or -ETIMEDOUT at `end`.
 */
static int gcr_addr_field(volatile uint8_t *dr, uint32_t end, uint8_t nib[GCR_ADDR_NIBBLES])
{
	for (uint32_t n = 1;; n++) {
		uint8_t b = iwm_byte(dr);

		if (b != GCR_MARK_1) {
			if (((n & (DEADLINE_EVERY - 1U)) == 0 || !(b & 0x80)) && past(end)) {
				return -ETIMEDOUT;
			}
			continue;
		}
		if (iwm_byte(dr) == GCR_MARK_2 && iwm_byte(dr) == GCR_MARK_ADDR) {
			break;
		}
	}
	for (int i = 0; i < GCR_ADDR_NIBBLES; i++) {
		nib[i] = iwm_byte(dr);
	}
	return 0;
}

/*
 * Wait for the next address field (raw into nib, *have set). If it is one
 * of this track side (ex; NULL = any) and its sector is wanted, read the 703
 * nibbles of its data field raw into gcr_raw[sector] and the address field
 * into gcr_addr_raw[sector]. Interrupts are locked by the caller. Returns
 * the sector, -EAGAIN (sector not wanted, or no data mark), -ESPIPE
 * (another track or side) or -ETIMEDOUT.
 */
static int gcr_next(const struct device *dev, uint32_t want, const struct gcr_expect *ex,
		    uint32_t end, uint8_t nib[GCR_ADDR_NIBBLES], bool *have)
{
	struct swim_data *d = dev->data;
	volatile uint8_t *dr = reg_addr(dev, Q6L);
	unsigned int i;
	uint8_t b = 0, sec, *raw;

	*have = false;
	if (gcr_addr_field(dr, end, nib) != 0) {
		return -ETIMEDOUT;
	}
	*have = true;
	if (ex != NULL && (nib[0] != ex->trk || nib[2] != ex->side)) {
		return -ESPIPE;
	}
	sec = gcr_dec_table[nib[1]];
	if (sec >= 12 || !(want & BIT(sec))) {
		return -EAGAIN;
	}
	/* Data mark D5 AA AD and the sector nibble after the epilogue and sync */
	for (i = 0; i < DATA_MARK_WINDOW; i++) {
		b = iwm_byte(dr);
		if (b == GCR_MARK_1 || !(b & 0x80)) {
			break;
		}
	}
	if (b != GCR_MARK_1 || iwm_byte(dr) != GCR_MARK_2 || iwm_byte(dr) != GCR_MARK_DATA ||
	    iwm_byte(dr) != nib[1]) {
		return -EAGAIN;
	}
	raw = d->gcr_raw[sec];
	for (i = 0; i < GCR_DATA_NIBBLES; i++) {
		raw[i] = iwm_byte(dr);
	}
	memcpy(d->gcr_addr_raw[sec], nib, GCR_ADDR_NIBBLES);
	return sec;
}

/* After the track read: is the sector read into gcr_raw[s] good? (decodes it) */
static bool gcr_sector_decode(struct swim_data *d, unsigned int s, unsigned int track,
			      unsigned int side)
{
	struct gcr_addr a;

	return gcr_addr_decode(d->gcr_addr_raw[s], &a) == 0 && a.sector == s &&
	       a.track == track && a.side == side &&
	       gcr_data_decode(d->gcr_raw[s], NULL, d->cache + s * FLOPPY_BLOCK_SIZE) == 0;
}

/* ---- MFM (ISM) sector reading ---- */

/* Restart the ISM read: it looks for a sync field and its first mark */
static void ism_restart_read(const struct device *dev)
{
	(void)rd(dev, R_ERROR);
	wr(dev, W_ZEROES, MODE_WRITE | MODE_ACTION);
	wr(dev, W_ONES, MODE_CLRFIFO);
	wr(dev, W_ZEROES, MODE_CLRFIFO);
	(void)rd(dev, R_ERROR);
	wr(dev, W_ONES, MODE_ACTION);
}

static inline void ism_stop(const struct device *dev)
{
	wr(dev, W_ZEROES, MODE_WRITE | MODE_ACTION);
}

/* Next byte from the FIFO (through rMark); -1 if none came in time */
static inline int ism_byte(volatile uint8_t *hs, volatile uint8_t *mk)
{
	uint16_t n = BYTE_POLLS;

	while (!(*hs & HS_ONE)) {
		if (--n == 0) {
			return -1;
		}
	}
	return *mk;
}

static inline bool ism_marks(volatile uint8_t *hs, volatile uint8_t *mk, uint8_t last)
{
	return ism_byte(hs, mk) == MFM_SYNC && ism_byte(hs, mk) == MFM_SYNC &&
	       ism_byte(hs, mk) == MFM_SYNC && ism_byte(hs, mk) == last;
}

/* Wait until the ISM has a byte; false at `end` */
static bool ism_wait_first(volatile uint8_t *hs, uint32_t end)
{
	for (uint32_t n = 1;; n++) {
		if (*hs & HS_ONE) {
			return true;
		}
		if ((n & (4U * DEADLINE_EVERY - 1U)) == 0 && past(end)) {
			return false;
		}
	}
}

/*
 * MFM: restart the ISM, wait for the next sync field and read an ID field
 * (FE C H R N CRC CRC, raw into idf); interrupts are locked by the caller.
 * Returns 0 (ISM still reading), -EAGAIN (ISM stopped) if the field was
 * not an ID field, -ETIMEDOUT (ISM stopped) at `end`.
 */
static int mfm_id_field(const struct device *dev, uint32_t end, uint8_t idf[7])
{
	volatile uint8_t *hs = reg_addr(dev, R_HANDSHAKE);
	volatile uint8_t *mk = reg_addr(dev, R_MARK);
	int c;

	ism_restart_read(dev);
	if (!ism_wait_first(hs, end)) {
		ism_stop(dev);
		return -ETIMEDOUT;
	}
	if (!ism_marks(hs, mk, MFM_IDAM)) {
		goto again;
	}
	idf[0] = MFM_IDAM;
	for (int i = 1; i < 7; i++) {
		c = ism_byte(hs, mk);
		if (c < 0) {
			goto again;
		}
		idf[i] = (uint8_t)c;
	}
	return 0;
again:
	ism_stop(dev);
	return -EAGAIN;
}

/*
 * MFM: wait for the next ID field (raw into idf, *have set) and, if it is
 * one of this track side (ex = {cyl, head}; NULL = any) and its sector is
 * wanted, read its data field into the cache (CRC bytes into mfm_crc, the
 * ID into mfm_id_raw). Interrupts are locked by the caller. Returns the
 * sector number (from 1), -EAGAIN, -ESPIPE or -ETIMEDOUT as gcr_next().
 */
static int mfm_next(const struct device *dev, uint32_t want, const uint8_t *ex, unsigned int spt,
		    uint32_t end, uint8_t idf[7], bool *have)
{
	struct swim_data *d = dev->data;
	volatile uint8_t *hs = reg_addr(dev, R_HANDSHAKE);
	volatile uint8_t *mk = reg_addr(dev, R_MARK);
	unsigned int i, sec;
	uint8_t *buf;
	int c = 0, err;

	*have = false;
	err = mfm_id_field(dev, end, idf);
	if (err) {
		return err;
	}
	*have = true;
	if (ex != NULL && (idf[1] != ex[0] || idf[2] != ex[1])) {
		err = -ESPIPE;
		goto out;
	}
	sec = idf[3];
	if (sec < 1 || sec > spt || idf[4] != MFM_SIZE_512 || !(want & BIT(sec - 1))) {
		err = -EAGAIN;
		goto out;
	}
	/* The data field: the ISM syncs again on its marks */
	ism_restart_read(dev);
	if (!ism_marks(hs, mk, MFM_DAM)) {
		err = -EAGAIN;
		goto out;
	}
	buf = d->cache + (sec - 1) * FLOPPY_BLOCK_SIZE;
	for (i = 0; i < FLOPPY_BLOCK_SIZE; i++) {
		c = ism_byte(hs, mk);
		if (c < 0) {
			break;
		}
		buf[i] = (uint8_t)c;
	}
	for (int k = 0; k < 2 && c >= 0; k++) {
		c = ism_byte(hs, mk);
		d->mfm_crc[sec - 1][k] = (uint8_t)c;
	}
	err = c < 0 ? -EAGAIN : (int)sec;
out:
	ism_stop(dev);
	if (err > 0) {
		memcpy(d->mfm_id_raw[sec - 1], idf + 1, 6);
	}
	return err;
}

/* After the track read: are the ID and the data of cache sector idx good? */
static bool mfm_sector_ok(struct swim_data *d, unsigned int idx, unsigned int track,
			  unsigned int side)
{
	static const uint8_t dam = MFM_DAM;
	uint8_t idf[7] = { MFM_IDAM };
	struct mfm_id id;
	uint16_t crc;

	memcpy(idf + 1, d->mfm_id_raw[idx], 6);
	if (mfm_id_check(idf, &id) != 0 || id.cyl != track || id.head != side ||
	    id.sector != idx + 1) {
		return false;
	}
	crc = mfm_crc16(MFM_CRC_SYNC, &dam, 1);
	crc = mfm_crc16(crc, d->cache + idx * FLOPPY_BLOCK_SIZE, FLOPPY_BLOCK_SIZE);
	return mfm_crc16(crc, d->mfm_crc[idx], 2) == 0;
}

/* ---- track cache ---- */

/*
 * Read the sectors of a track side that are not cached yet; the caller has
 * powered up, sought and set the cache to this track. Sectors are collected
 * raw as they pass, in bursts with interrupts locked, and checked once the
 * attempt is over. Returns 0 once `need` (bit map) is cached, -ESPIPE when
 * the head is on another track, else -EIO.
 */
static int read_track(const struct device *dev, unsigned int track, unsigned int side,
		      uint32_t need)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	bool gcr = floppy_format_is_gcr(v->fmt);
	unsigned int spt = floppy_track_sectors(v->fmt, track);
	uint32_t all = BIT_MASK(spt);
	struct gcr_expect gex;
	uint8_t mex[2] = { (uint8_t)track, (uint8_t)side };
	int wrong = 0;

	gcr_expect_init(&gex, track, side);
	d->stats.track_reads++;
	for (int attempt = 0; attempt < TRACK_ATTEMPTS; attempt++) {
		uint32_t end = deadline(TRACK_TIMEOUT_MS);
		uint32_t want = all & ~d->cache_valid;
		uint32_t got = 0;
		bool timeout = false;

		if (attempt > 0) {
			d->stats.retries++;
		}
		drv_addr(dev, DR_RDDATA0 | (side & 1));
		/* between bursts only the interrupt handlers run, no threads */
		k_sched_lock();
		while ((want & ~got) && !timeout && wrong < 3) {
			unsigned int key = irq_lock();
			uint32_t bend = burst_end(end, BURST_MS);
			uint32_t bmax = burst_end(end, BURST_MAX_MS);

			while (want & ~got) {
				uint8_t raw[7];
				bool have;
				int r;

				if (gcr) {
					r = gcr_next(dev, want & ~got, &gex, bend, raw, &have);
				} else {
					r = mfm_next(dev, want & ~got, mex, spt, bend, raw, &have);
					if (r > 0) {
						r--; /* bit / cache index */
					}
				}
				if (r >= 0) {
					got |= BIT(r);
				} else if (r == -ESPIPE) {
					if (++wrong >= 3) {
						break;
					}
				} else if (r == -ETIMEDOUT) {
					break;
				}
				/*
				 * After BURST_MS, go on while the sectors that pass
				 * are wanted (up to BURST_MAX_MS). This also keeps
				 * the cycle counter from missing a wrap.
				 */
				if (past(bend) && (r < 0 || past(bmax))) {
					break;
				}
			}
			irq_unlock(key);
			timeout = past(end);
		}
		k_sched_unlock();
		/* Check what came in (interrupts on) */
		for (unsigned int s = 0; s < spt; s++) {
			if (!(got & BIT(s))) {
				continue;
			}
			if (gcr ? !gcr_sector_decode(d, s, track, side)
				: !mfm_sector_ok(d, s, track, side)) {
				d->stats.crc_errors++;
				continue;
			}
			d->cache_valid |= BIT(s);
			d->stats.sectors_read++;
		}
		if ((d->cache_valid & need) == need) {
			return 0;
		}
		if (wrong >= 3) {
			d->stats.seek_errors++;
			return -ESPIPE;
		}
		k_yield();
	}
	return -EIO;
}

/* ---- format detection ---- */

static int detect_format(const struct device *dev)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	uint8_t raw[7];
	uint32_t end;
	bool have;
	int err;

	if (v->fmt != FLOPPY_FMT_NONE) {
		return 0;
	}
	cache_drop(d);
	drv_enable(dev);
	if (drv_sense(dev, DR_CISTN)) {
		v->disk_in = false;
		if (!v->motor) {
			drv_disable(dev);
		}
		return -ENXIO;
	}
	v->disk_in = true;
	v->wp = !drv_sense(dev, DR_WRTPRT);
	v->hd = v->type == SWIM_DRIVE_SUPERDRIVE && !drv_sense(dev, DR_HD);

	if (!v->hd) {
		struct gcr_addr a;

		err = power_up(dev, false);
		if (err) {
			return err;
		}
		if (v->track < 0 && recal(dev) != 0) {
			return -EIO;
		}
		drv_addr(dev, DR_RDDATA0);
		end = deadline(600);
		for (int i = 0; i < 24; i++) {
			unsigned int key = irq_lock();

			err = gcr_next(dev, 0, NULL, burst_end(end, BURST_MS), raw, &have);
			irq_unlock(key);
			if (err == -ETIMEDOUT && past(end)) {
				break;
			}
			if (have && gcr_addr_decode(raw, &a) == 0) {
				struct floppy_probe p = {
					.two_sided = v->type != SWIM_DRIVE_400K,
					.gcr = &a,
				};

				v->gcr_format = a.format;
				v->fmt = floppy_detect(&p);
				return 0;
			}
		}
	}
	if (v->type != SWIM_DRIVE_SUPERDRIVE) {
		return -ENOTSUP;
	}
	/* MFM */
	err = power_up(dev, true);
	if (err) {
		return err;
	}
	if (v->track < 0 && recal(dev) != 0) {
		return -EIO;
	}
	if (v->hd) {
		struct floppy_probe p = { .superdrive = true, .two_sided = true, .hd_media = true };

		v->fmt = floppy_detect(&p);
		return 0;
	}
	drv_addr(dev, DR_RDDATA0);
	end = deadline(600);
	for (int i = 0; i < 24; i++) {
		struct mfm_id id;
		unsigned int key = irq_lock();

		err = mfm_next(dev, 0, NULL, 18, burst_end(end, BURST_MS), raw, &have);
		irq_unlock(key);
		if (err == -ETIMEDOUT && past(end)) {
			break;
		}
		if (have && mfm_id_check(raw, &id) == 0) {
			struct floppy_probe p = {
				.superdrive = true, .two_sided = true, .mfm = &id,
			};

			v->fmt = floppy_detect(&p);
			if (v->fmt != FLOPPY_FMT_NONE) {
				return 0;
			}
		}
	}
	return -ENOTSUP;
}

/* Lock held: format known, motor on, register set and drive mode right */
static int prepare(const struct device *dev)
{
	struct swim_data *d = dev->data;
	int err = ensure_probed(dev);

	if (err) {
		return err;
	}
	err = detect_format(dev);
	if (err) {
		return err;
	}
	return power_up(dev, !floppy_format_is_gcr(d->drv[d->cur].fmt));
}

static unsigned int sector_index(enum floppy_format fmt, const struct floppy_chs *c)
{
	return floppy_format_is_gcr(fmt) ? c->sector : c->sector - 1U;
}

static bool cache_is(struct swim_data *d, const struct floppy_chs *c)
{
	return d->cache_ok && d->cache_drive == d->cur && d->cache_track == c->track &&
	       d->cache_side == c->side;
}

static int read_block(const struct device *dev, uint32_t block, uint8_t *out)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	struct floppy_chs c;
	unsigned int idx;
	int err;

	err = floppy_block_to_chs(v->fmt, block, &c);
	if (err) {
		return err;
	}
	idx = sector_index(v->fmt, &c);
	if (!cache_is(d, &c)) {
		cache_drop(d);
		d->cache_ok = true;
		d->cache_drive = d->cur;
		d->cache_track = c.track;
		d->cache_side = c.side;
	}
	if (d->cache_valid & BIT(idx)) {
		d->stats.cache_hits++;
	} else {
		for (int pass = 0; pass < 2; pass++) {
			err = seek(dev, c.track);
			if (err == 0) {
				/* a recalibration dropped the cache */
				d->cache_ok = true;
				err = read_track(dev, c.track, c.side, BIT(idx));
			}
			if (err != -ESPIPE) {
				break;
			}
			LOG_WRN("track %u: wrong track, recalibrating", c.track);
			v->track = -1;
		}
		if (err) {
			return err;
		}
	}
	memcpy(out, d->cache + idx * FLOPPY_BLOCK_SIZE, FLOPPY_BLOCK_SIZE);
	return 0;
}

/* ---- writing ---- */

#if defined(CONFIG_SWIM_FLOPPY_WRITE)

/*
 * GCR: wait for the address field of the sector (all five nibbles compared
 * raw) and write wbuf (len bytes: sync, data mark, data field, epilogue)
 * in place of its data field, right after the address field's DE AA.
 */
static int gcr_write_sector(const struct device *dev, const struct floppy_chs *c, size_t len)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	volatile uint8_t *q6l = reg_addr(dev, Q6L);
	volatile uint8_t *q6h = reg_addr(dev, Q6H);
	uint32_t end = deadline(TRACK_TIMEOUT_MS);
	const uint8_t *p = d->wbuf, *e = d->wbuf + len;
	struct gcr_addr a = {
		.track = c->track, .side = c->side, .sector = c->sector, .format = v->gcr_format,
	};
	uint8_t want[GCR_ADDR_NIBBLES], nib[GCR_ADDR_NIBBLES];
	unsigned int key;
	uint32_t bend;
	int wrong = 0;
	uint16_t polls;

	gcr_addr_encode(&a, want);
	drv_addr(dev, DR_RDDATA0 | (c->side & 1));
	key = irq_lock();
	bend = burst_end(end, BURST_MS);
	for (;;) {
		if (gcr_addr_field(q6l, bend, nib) != 0) {
			/* let the interrupts run, then look on */
			irq_unlock(key);
			if (past(end)) {
				return -ETIMEDOUT;
			}
			key = irq_lock();
			bend = burst_end(end, BURST_MS);
			continue;
		}
		if (nib[1] == want[1] && nib[0] == want[0] && nib[2] == want[2] &&
		    nib[3] == want[3] && nib[4] == want[4]) {
			break;
		}
		if ((nib[0] != want[0] || nib[2] != want[2]) && ++wrong >= 3) {
			irq_unlock(key);
			return -ESPIPE;
		}
	}
	/* epilogue DE AA, then write mode: Q6H, first byte to Q7H */
	(void)iwm_byte(q6l);
	(void)iwm_byte(q6l);
	(void)*q6h;
	*reg_addr(dev, Q7H) = *p++;
	/* handshake (Q6L with Q7 set) bit 7: room for the next byte */
	while (p < e) {
		polls = BYTE_POLLS;
		while (!(*q6l & IWM_HS_READY) && --polls) {
		}
		*q6h = *p++;
	}
	/* until the last byte has left the shifter (underrun) */
	for (polls = BYTE_POLLS; polls && (*q6l & IWM_HS_NOUNDR); polls--) {
	}
	(void)rd(dev, Q7L);
	(void)rd(dev, Q6L);
	irq_unlock(key);
	return 0;
}

static int gcr_write_block(const struct device *dev, const struct floppy_chs *c,
			   const uint8_t *data)
{
	struct swim_data *d = dev->data;
	static const uint8_t sync[6] = { 0xFF, 0x3F, 0xCF, 0xF3, 0xFC, 0xFF };
	size_t n = 0;

	memcpy(d->wbuf, sync, sizeof(sync));
	n += sizeof(sync);
	d->wbuf[n++] = GCR_MARK_1;
	d->wbuf[n++] = GCR_MARK_2;
	d->wbuf[n++] = GCR_MARK_DATA;
	d->wbuf[n++] = gcr_enc_table[c->sector];
	gcr_data_encode(NULL, data, d->wbuf + n);
	n += GCR_DATA_NIBBLES;
	d->wbuf[n++] = GCR_SLIP_1;
	d->wbuf[n++] = GCR_SLIP_2;
	d->wbuf[n++] = 0xFF;
	d->wbuf[n++] = 0xFF;
	return gcr_write_sector(dev, c, n);
}

/* ISM: put one byte in the FIFO when there is room; false on timeout */
static inline bool ism_put(volatile uint8_t *hs, volatile uint8_t *reg, uint8_t v)
{
	uint16_t n = BYTE_POLLS;

	while (!(*hs & HS_ONE)) {
		if (--n == 0) {
			return false;
		}
	}
	*reg = v;
	return true;
}

/*
 * MFM: wait for the ID field of the sector (compared raw, CRC included) and
 * write gap 2, sync, data mark, the data, its CRC (the ISM appends it) and a
 * few gap bytes in place of its data field.
 */
static int mfm_write_block(const struct device *dev, const struct floppy_chs *c,
			   const uint8_t *data)
{
	volatile uint8_t *hs = reg_addr(dev, R_HANDSHAKE);
	volatile uint8_t *wd = reg_addr(dev, W_DATA);
	volatile uint8_t *wm = reg_addr(dev, W_MARK);
	volatile uint8_t *wc = reg_addr(dev, W_CRC);
	uint32_t end = deadline(TRACK_TIMEOUT_MS);
	uint8_t want[7] = { MFM_IDAM, c->track, c->side, c->sector, MFM_SIZE_512 };
	uint8_t idf[7];
	uint16_t crc;
	uint32_t bend;
	unsigned int key, i;
	int wrong = 0, err;
	bool ok = true;

	crc = mfm_crc16(MFM_CRC_SYNC, want, 5);
	want[5] = (uint8_t)(crc >> 8);
	want[6] = (uint8_t)crc;
	drv_addr(dev, DR_RDDATA0 | (c->side & 1));
	key = irq_lock();
	bend = burst_end(end, BURST_MS);
	for (;;) {
		err = mfm_id_field(dev, bend, idf);
		if (err == -ETIMEDOUT) {
			irq_unlock(key);
			if (past(end)) {
				return err;
			}
			key = irq_lock();
			bend = burst_end(end, BURST_MS);
			continue;
		}
		if (err) {
			continue;
		}
		if (idf[3] == want[3] && idf[1] == want[1] && idf[2] == want[2] &&
		    idf[4] == want[4] && idf[5] == want[5] && idf[6] == want[6]) {
			break;
		}
		ism_stop(dev);
		if ((idf[1] != want[1] || idf[2] != want[2]) && ++wrong >= 3) {
			irq_unlock(key);
			return -ESPIPE;
		}
	}
	/* Write: gap 2, sync, data mark, data, CRC, a few gap bytes */
	wr(dev, W_ZEROES, MODE_ACTION);
	wr(dev, W_ONES, MODE_WRITE);
	wr(dev, W_ONES, MODE_CLRFIFO);
	wr(dev, W_ZEROES, MODE_CLRFIFO);
	(void)rd(dev, R_ERROR);
	*wd = 0x4E;
	*wd = 0x4E;
	wr(dev, W_ONES, MODE_ACTION);
	for (i = 0; i < 20 && ok; i++) {
		ok = ism_put(hs, wd, 0x4E);
	}
	for (i = 0; i < 12 && ok; i++) {
		ok = ism_put(hs, wd, 0x00);
	}
	for (i = 0; i < 3 && ok; i++) {
		ok = ism_put(hs, wm, MFM_SYNC);
	}
	ok = ok && ism_put(hs, wd, MFM_DAM);
	for (i = 0; i < FLOPPY_BLOCK_SIZE && ok; i++) {
		ok = ism_put(hs, wd, data[i]);
	}
	ok = ok && ism_put(hs, wc, 0);
	for (i = 0; i < 4 && ok; i++) {
		ok = ism_put(hs, wd, 0x4E);
	}
	/* until the FIFO is empty and the last byte is out */
	for (uint16_t n = BYTE_POLLS; n && !(*hs & HS_EMPTY); n--) {
	}
	k_busy_wait(40);
	wr(dev, W_ZEROES, MODE_WRITE | MODE_ACTION);
	irq_unlock(key);
	return ok ? 0 : -EIO;
}

static int write_block(const struct device *dev, uint32_t block, const uint8_t *data)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[d->cur];
	struct floppy_chs c;
	unsigned int idx;
	int err;

	err = floppy_block_to_chs(v->fmt, block, &c);
	if (err) {
		return err;
	}
	for (int attempt = 0; attempt < WRITE_ATTEMPTS; attempt++) {
		if (attempt > 0) {
			d->stats.retries++;
		}
		err = seek(dev, c.track);
		if (err) {
			continue;
		}
		err = floppy_format_is_gcr(v->fmt) ? gcr_write_block(dev, &c, data)
						   : mfm_write_block(dev, &c, data);
		if (err == -ESPIPE) {
			d->stats.seek_errors++;
			v->track = -1;
			continue;
		}
		if (err == 0) {
			break;
		}
	}
	if (err) {
		return err;
	}
	d->stats.sectors_written++;
	idx = sector_index(v->fmt, &c);
	if (cache_is(d, &c)) {
		memcpy(d->cache + idx * FLOPPY_BLOCK_SIZE, data, FLOPPY_BLOCK_SIZE);
		d->cache_valid |= BIT(idx);
	}
	return 0;
}

#endif /* CONFIG_SWIM_FLOPPY_WRITE */

/* ---- public API ---- */

static void io_done(struct swim_data *d, int err)
{
	d->last_io = k_uptime_get();
	if (err) {
		d->stats.errors++;
	}
}

int swim_read(const struct device *dev, uint32_t block, uint32_t count, void *buf)
{
	struct swim_data *d = dev->data;
	uint8_t *out = buf;
	int err;

	k_mutex_lock(&d->lock, K_FOREVER);
	err = prepare(dev);
	if (err == 0 && (block + count > floppy_format_blocks(d->drv[d->cur].fmt) ||
			 block + count < block)) {
		err = -EINVAL;
	}
	for (uint32_t i = 0; err == 0 && i < count; i++) {
		err = read_block(dev, block + i, out + i * FLOPPY_BLOCK_SIZE);
	}
	io_done(d, err);
	k_mutex_unlock(&d->lock);
	return err;
}

int swim_write(const struct device *dev, uint32_t block, uint32_t count, const void *buf)
{
#if defined(CONFIG_SWIM_FLOPPY_WRITE)
	struct swim_data *d = dev->data;
	const uint8_t *in = buf;
	int err;

	k_mutex_lock(&d->lock, K_FOREVER);
	err = prepare(dev);
	if (err == 0) {
		struct swim_drive *v = &d->drv[d->cur];

		v->wp = !drv_sense(dev, DR_WRTPRT);
		if (v->wp) {
			err = -EROFS;
		} else if (block + count > floppy_format_blocks(v->fmt) || block + count < block) {
			err = -EINVAL;
		}
	}
	for (uint32_t i = 0; err == 0 && i < count; i++) {
		err = write_block(dev, block + i, in + i * FLOPPY_BLOCK_SIZE);
	}
	io_done(d, err);
	k_mutex_unlock(&d->lock);
	return err;
#else
	ARG_UNUSED(dev);
	ARG_UNUSED(block);
	ARG_UNUSED(count);
	ARG_UNUSED(buf);
	return -EROFS;
#endif
}

int swim_get_format(const struct device *dev, enum floppy_format *fmt)
{
	struct swim_data *d = dev->data;
	int err;

	k_mutex_lock(&d->lock, K_FOREVER);
	err = ensure_probed(dev);
	if (err == 0) {
		err = detect_format(dev);
	}
	*fmt = err ? FLOPPY_FMT_NONE : d->drv[d->cur].fmt;
	io_done(d, 0);
	k_mutex_unlock(&d->lock);
	return err;
}

/* Lock held: refresh disk-in/write-protect of a drive (no motor change). */
static bool refresh_drive(const struct device *dev, unsigned int i)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v = &d->drv[i];
	uint8_t keep = d->cur;
	bool was = v->disk_in;

	if (v->type == SWIM_DRIVE_NONE) {
		return false;
	}
	if (i != keep && d->drv[keep].motor) {
		/* do not deselect a running drive */
		return false;
	}
	d->cur = (uint8_t)i;
	drv_enable(dev);
	v->disk_in = !drv_sense(dev, DR_CISTN);
	if (v->disk_in) {
		v->wp = !drv_sense(dev, DR_WRTPRT);
		v->hd = v->type == SWIM_DRIVE_SUPERDRIVE && !drv_sense(dev, DR_HD);
	}
	if (!v->motor) {
		drv_disable(dev);
	}
	d->cur = keep;
	if (keep != i && d->drv[keep].type != SWIM_DRIVE_NONE) {
		mac_via_update(MAC_VIA_ORA, VIA_PA_DRIVESEL, keep ? VIA_PA_DRIVESEL : 0);
	}
	if (was != v->disk_in) {
		forget_disk(d, v);
		if (!v->disk_in) {
			v->motor = false;
		}
		d->generation++;
		d->stats.changes++;
		return true;
	}
	return false;
}

int swim_get_status(const struct device *dev, struct swim_status *st)
{
	struct swim_data *d = dev->data;

	k_mutex_lock(&d->lock, K_FOREVER);
	if (!d->probed) {
		probe_controller(dev);
	}
	for (unsigned int i = 0; i < SWIM_DRIVES; i++) {
		struct swim_drive *v = &d->drv[i];

		(void)refresh_drive(dev, i);
		st->drv[i] = (struct swim_drive_status){
			.type = v->type,
			.disk_in = v->disk_in,
			.write_protected = v->wp,
			.hd_media = v->hd,
			.motor_on = v->motor,
			.format = v->fmt,
			.track = v->track,
		};
	}
	st->is_swim = d->is_swim;
	st->ism_selected = d->ism;
	st->drive = d->cur;
	st->stats = d->stats;
	k_mutex_unlock(&d->lock);
	return 0;
}

int swim_select_drive(const struct device *dev, unsigned int drive)
{
	struct swim_data *d = dev->data;
	int err = 0;

	if (drive >= SWIM_DRIVES) {
		return -EINVAL;
	}
	k_mutex_lock(&d->lock, K_FOREVER);
	if (!d->probed) {
		probe_controller(dev);
	}
	if (d->drv[drive].type == SWIM_DRIVE_NONE) {
		err = -ENODEV;
	} else if (drive != d->cur) {
		if (d->drv[d->cur].motor) {
			power_down(dev);
		}
		d->cur = (uint8_t)drive;
	}
	k_mutex_unlock(&d->lock);
	return err;
}

int swim_eject(const struct device *dev)
{
	struct swim_data *d = dev->data;
	struct swim_drive *v;
	int err;

	k_mutex_lock(&d->lock, K_FOREVER);
	err = ensure_probed(dev);
	v = &d->drv[d->cur];
	if (err == 0) {
		drv_enable(dev);
		if (drv_sense(dev, DR_CISTN)) {
			err = -ENXIO;
		} else {
			drv_cmd(dev, DC_MOTOROFF);
			v->motor = false;
			drv_cmd(dev, DC_EJECT);
			/* the 800K drive and the SuperDrive finish the eject alone */
			for (int i = 0; i < 20 && !drv_sense(dev, DR_CISTN); i++) {
				k_msleep(50);
			}
		}
		drv_disable(dev);
		(void)refresh_drive(dev, d->cur);
	}
	k_mutex_unlock(&d->lock);
	return err;
}

int swim_motor_off(const struct device *dev)
{
	struct swim_data *d = dev->data;

	k_mutex_lock(&d->lock, K_FOREVER);
	if (d->probed) {
		power_down(dev);
	}
	k_mutex_unlock(&d->lock);
	return 0;
}

int swim_set_change_callback(const struct device *dev, swim_change_cb_t cb, void *user)
{
	struct swim_data *d = dev->data;

	k_mutex_lock(&d->lock, K_FOREVER);
	d->change_cb = cb;
	d->change_user = user;
	k_mutex_unlock(&d->lock);
	return 0;
}

uint32_t swim_media_generation(const struct device *dev)
{
	struct swim_data *d = dev->data;

	return d->generation;
}

/* ---- disk change detection, motor off, announcements ---- */

#if defined(CONFIG_SWIM_FLOPPY_ANNOUNCE)
static int hfs_cb_read(void *ctx, uint32_t block, uint32_t count, void *buf)
{
	return swim_read(ctx, block, count, buf);
}

static void announce(const struct device *dev, unsigned int drive, bool in)
{
	static struct hfs_vol vol;
	static uint8_t blk[FLOPPY_BLOCK_SIZE];
	const struct shell *sh = NULL;
	enum floppy_format fmt = FLOPPY_FMT_NONE;
	char what[48] = "";

#if defined(CONFIG_SHELL_BACKEND_MAC)
	if (!shell_mac_suspended()) {
		sh = shell_backend_mac_get_ptr();
	}
#endif
	if (in) {
		struct swim_data *d = dev->data;
		unsigned int keep = d->cur;

		if (swim_select_drive(dev, drive) == 0 && swim_get_format(dev, &fmt) == 0) {
			if (hfs_mount(&vol, hfs_cb_read, (void *)dev) == 0) {
				snprintf(what, sizeof(what), ", HFS \"%s\"", vol.name);
			} else if (swim_read(dev, 0, 1, blk) == 0 && blk[510] == 0x55 &&
				   blk[511] == 0xAA) {
				snprintf(what, sizeof(what), ", FAT");
			}
		}
		(void)swim_select_drive(dev, keep);
	}
	if (in) {
		LOG_INF("disk in drive %u: %s%s", drive, floppy_format_name(fmt), what);
	} else {
		LOG_INF("disk ejected from drive %u", drive);
	}
	if (sh != NULL) {
		if (in) {
			shell_info(sh, "floppy: disk in drive %u: %s%s", drive,
				   floppy_format_name(fmt), what);
		} else {
			shell_info(sh, "floppy: disk ejected from drive %u", drive);
		}
	}
}
#endif

/*
 * Every poll_ms: motor off when idle, sense the disk switches and report
 * each insertion or removal once, also those the shell or a read noticed
 * first (e.g. `floppy eject`): to the change callback (the shell unmounts
 * its file system) and on the screen.
 */
static void poll_handler(struct k_work *work)
{
	struct k_work_delayable *dw = k_work_delayable_from_work(work);
	struct swim_data *d = CONTAINER_OF(dw, struct swim_data, poll_work);
	const struct device *dev = d->dev;
	const struct swim_config *cfg = dev->config;
	bool changed[SWIM_DRIVES] = { false };
	bool in[SWIM_DRIVES] = { false };
	swim_change_cb_t cb = NULL;
	void *user = NULL;

	if (k_mutex_lock(&d->lock, K_NO_WAIT) == 0) {
		if (!d->probed) {
			probe_controller(dev);
		}
		if (d->drv[d->cur].motor && k_uptime_get() - d->last_io >= cfg->motor_off_ms) {
			power_down(dev);
		}
		for (unsigned int i = 0; i < SWIM_DRIVES; i++) {
			if (d->drv[i].type == SWIM_DRIVE_NONE) {
				continue;
			}
			if (cfg->poll_ms > 0) {
				(void)refresh_drive(dev, i);
			}
			in[i] = d->drv[i].disk_in;
			changed[i] = in[i] != d->reported_in[i];
			d->reported_in[i] = in[i];
		}
		cb = d->change_cb;
		user = d->change_user;
		k_mutex_unlock(&d->lock);
	}
	for (unsigned int i = 0; i < SWIM_DRIVES; i++) {
		if (!changed[i]) {
			continue;
		}
		if (cb != NULL) {
			cb(dev, i, in[i], user);
		}
#if defined(CONFIG_SWIM_FLOPPY_ANNOUNCE)
		announce(dev, i, in[i]);
#endif
	}
	k_work_reschedule_for_queue(&d->wq, &d->poll_work,
				    K_MSEC(cfg->poll_ms > 0 ? cfg->poll_ms : 1000));
}

/* ---- disk_access ---- */

#if defined(CONFIG_DISK_ACCESS)
static int disk_swim_init(struct disk_info *disk)
{
	ARG_UNUSED(disk);
	return 0;
}

static int disk_swim_status(struct disk_info *disk)
{
	const struct device *dev = disk->dev;
	struct swim_data *d = dev->data;
	int st = DISK_STATUS_OK;

	k_mutex_lock(&d->lock, K_FOREVER);
	if (ensure_probed(dev) != 0) {
		st = DISK_STATUS_NOMEDIA;
	} else {
		struct swim_drive *v = &d->drv[d->cur];

		(void)refresh_drive(dev, d->cur);
		if (!v->disk_in) {
			st = DISK_STATUS_NOMEDIA;
		} else if (v->wp || !IS_ENABLED(CONFIG_SWIM_FLOPPY_WRITE)) {
			st = DISK_STATUS_WR_PROTECT;
		}
	}
	k_mutex_unlock(&d->lock);
	return st;
}

static int disk_swim_read(struct disk_info *disk, uint8_t *buf, uint32_t start, uint32_t n)
{
	return swim_read(disk->dev, start, n, buf) ? -EIO : 0;
}

static int disk_swim_write(struct disk_info *disk, const uint8_t *buf, uint32_t start,
			   uint32_t n)
{
	return swim_write(disk->dev, start, n, buf) ? -EIO : 0;
}

static int disk_swim_ioctl(struct disk_info *disk, uint8_t cmd, void *buff)
{
	enum floppy_format fmt;

	switch (cmd) {
	case DISK_IOCTL_GET_SECTOR_COUNT:
		if (swim_get_format(disk->dev, &fmt) != 0) {
			return -EIO;
		}
		*(uint32_t *)buff = floppy_format_blocks(fmt);
		return 0;
	case DISK_IOCTL_GET_SECTOR_SIZE:
		*(uint32_t *)buff = FLOPPY_BLOCK_SIZE;
		return 0;
	case DISK_IOCTL_GET_ERASE_BLOCK_SZ:
		*(uint32_t *)buff = 1;
		return 0;
	case DISK_IOCTL_CTRL_SYNC:
	case DISK_IOCTL_CTRL_DEINIT:
		return 0;
	case DISK_IOCTL_CTRL_INIT:
		return (disk_swim_status(disk) & DISK_STATUS_NOMEDIA) ? -ENXIO : 0;
	default:
		return -EINVAL;
	}
}

static const struct disk_operations swim_disk_ops = {
	.init = disk_swim_init,
	.status = disk_swim_status,
	.read = disk_swim_read,
	.write = disk_swim_write,
	.ioctl = disk_swim_ioctl,
};
#endif /* CONFIG_DISK_ACCESS */

static int swim_init(const struct device *dev)
{
	static const struct k_work_queue_config wq_cfg = { .name = "floppy" };
	const struct swim_config *cfg = dev->config;
	struct swim_data *d = dev->data;

	d->dev = dev;
	k_mutex_init(&d->lock);
	k_work_queue_init(&d->wq);
	k_work_queue_start(&d->wq, swim_stack, K_THREAD_STACK_SIZEOF(swim_stack),
			   CONFIG_SWIM_FLOPPY_THREAD_PRIORITY, &wq_cfg);
	k_work_init_delayable(&d->poll_work, poll_handler);
	/*
	 * The first poll probes the controller and drives (it may wait for
	 * the IWM's motor timer), off the boot path.
	 */
	k_work_schedule_for_queue(&d->wq, &d->poll_work, K_MSEC(500));
#if defined(CONFIG_DISK_ACCESS)
	d->disk.name = cfg->disk_name;
	d->disk.ops = &swim_disk_ops;
	d->disk.dev = dev;
	return disk_access_register(&d->disk);
#else
	ARG_UNUSED(cfg);
	return 0;
#endif
}

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one SWIM");

#define SWIM_INIT(n)                                                                     \
	static const struct swim_config swim_cfg_##n = {                                 \
		.base = DT_INST_REG_ADDR(n),                                             \
		.disk_name = DT_INST_PROP(n, disk_name),                                 \
		.motor_off_ms = DT_INST_PROP(n, motor_off_ms),                           \
		.poll_ms = DT_INST_PROP(n, poll_ms),                                     \
	};                                                                               \
	static struct swim_data swim_data_##n;                                           \
	DEVICE_DT_INST_DEFINE(n, swim_init, NULL, &swim_data_##n, &swim_cfg_##n,         \
			      POST_KERNEL, CONFIG_SWIM_FLOPPY_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(SWIM_INIT)
