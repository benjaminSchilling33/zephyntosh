/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * NCR 5380 / 53C80 polled SCSI initiator.
 *
 * Written from the NCR 5380 data sheet, the SE ROM SCSI Manager
 * (mac_rom se/os/scsi_mgr.s, MIT: arbitration 412-447, selection 448-480,
 * pseudo-DMA 524-700) and MAME's ncr5380 model for register semantics.
 * Behavioural facts about BlueSCSI timing (1 ms selection delay for SCSI-1
 * hosts, 75/300 us gaps in DaynaPORT reads) are from BlueSCSI-v2
 * lib/SCSI2SD/src/firmware/scsi.c:923-944 and network.c:316,329 at tag
 * v2026.08.17.
 *
 * Model: single initiator, one command at a time, no ATN (so no IDENTIFY,
 * no disconnect), all waits polled. The bus lock is a recursive k_mutex.
 */

#define DT_DRV_COMPAT ncr_5380

#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>

#include <mac/scsi.h>
#include <mac/ncr5380_regs.h>
#include <mac/ncr5380_io.h>
#include <mac/entropy.h>

LOG_MODULE_REGISTER(scsi_ncr5380, CONFIG_SCSI_LOG_LEVEL);

/* Number of register polls before a wait starts to count time. */
#define NCR_FAST_SPINS    32
/* Busy-wait step while spinning (us). */
#define NCR_WAIT_STEP_US  5
/* Arbitration attempts (nugget/ROM use ~20 with ~50 us back-off). */
#define NCR_ARB_TRIES     20
/* Max bytes drained/padded by the default data phase before giving up. */
#define NCR_MAX_SLACK     65536U

struct ncr5380_config {
	mem_addr_t rd_base;   /* register n read at rd_base + (n << shift) */
	mem_addr_t wr_base;   /* register n written at wr_base + (n << shift) */
	mem_addr_t dack_rd;   /* pseudo-DMA read address */
	mem_addr_t dack_wr;   /* pseudo-DMA write address */
	bool has_dack;
	uint8_t shift;
	uint8_t host_id;
	uint16_t sel_timeout_ms;
	uint16_t reset_recovery_ms;
};

struct ncr5380_data {
	struct k_mutex lock;
	struct scsi_host_stats stats;
};

/* ---------------------------------------------------------------------- */
/* Register access                                                         */

static ALWAYS_INLINE uint8_t ncr_rd(const struct ncr5380_config *cfg, unsigned int reg)
{
	return ncr5380_io_read8(cfg->rd_base + ((mem_addr_t)reg << cfg->shift));
}

static ALWAYS_INLINE void ncr_wr(const struct ncr5380_config *cfg, unsigned int reg, uint8_t v)
{
	ncr5380_io_write8(v, cfg->wr_base + ((mem_addr_t)reg << cfg->shift));
}

static void ncr_idle(const struct ncr5380_config *cfg)
{
	ncr_wr(cfg, NCR5380_MR, 0);
	ncr_wr(cfg, NCR5380_TCR, 0);
	ncr_wr(cfg, NCR5380_ICR, 0);
	ncr_wr(cfg, NCR5380_SER, 0);
}

/* ---------------------------------------------------------------------- */
/* Waiting                                                                 */

/*
 * Timeout bookkeeping that works with a coarse (120 Hz, non-tickless)
 * system clock: short waits are accounted by busy-wait steps, long waits
 * sleep one tick at a time. Register access time is not counted, so the
 * real timeout is never shorter than requested.
 */
struct ncr_waiter {
	uint32_t left_us;
	uint32_t busy_us;
	uint16_t spins;
	bool may_sleep;
};

static inline void ncr_waiter_init(struct ncr_waiter *w, uint32_t timeout_us, bool may_sleep)
{
	w->left_us = timeout_us;
	w->busy_us = 0;
	w->spins = 0;
	w->may_sleep = may_sleep && !k_is_in_isr() && !k_is_pre_kernel();
}

/* Returns false when the timeout has expired. */
static bool ncr_waiter_step(struct ncr_waiter *w)
{
	if (w->spins < NCR_FAST_SPINS) {
		w->spins++;
		return true;
	}
	if (w->left_us == 0) {
		return false;
	}
	if (!w->may_sleep || w->busy_us < CONFIG_SCSI_NCR5380_SPIN_US) {
		uint32_t s = MIN((uint32_t)NCR_WAIT_STEP_US, w->left_us);

		k_busy_wait(s);
		w->left_us -= s;
		w->busy_us += s;
	} else {
		int64_t t0 = k_uptime_ticks();
		uint32_t t;

		k_sleep(K_TICKS(1));
		t = k_ticks_to_us_floor32((uint32_t)(k_uptime_ticks() - t0));
		w->left_us -= MIN(MAX(t, 1U), w->left_us);
	}
	return true;
}

/* Wait until (CSR & mask) == val. */
static int ncr_wait_csr(const struct ncr5380_config *cfg, uint8_t mask, uint8_t val,
			uint32_t timeout_us, bool may_sleep)
{
	struct ncr_waiter w;

	ncr_waiter_init(&w, timeout_us, may_sleep);
	do {
		if ((ncr_rd(cfg, NCR5380_CSR) & mask) == val) {
			return 0;
		}
	} while (ncr_waiter_step(&w));

	return ((ncr_rd(cfg, NCR5380_CSR) & mask) == val) ? 0 : -ETIMEDOUT;
}

/*
 * Wait for REQ while the target holds BSY.
 * Returns the CSR value (>= 0), -ENOTCONN on bus free, -ETIMEDOUT.
 */
static int ncr_wait_req(const struct ncr5380_config *cfg, uint32_t timeout_us)
{
	struct ncr_waiter w;
	uint8_t csr;

	/* Fast path, once per PIO byte: the target is usually already there. */
	csr = ncr_rd(cfg, NCR5380_CSR);
	if (!(csr & NCR5380_CSR_BSY)) {
		return -ENOTCONN;
	}
	if (csr & NCR5380_CSR_REQ) {
		return csr;
	}
	ncr_waiter_init(&w, timeout_us, true);
	do {
		csr = ncr_rd(cfg, NCR5380_CSR);
		if (!(csr & NCR5380_CSR_BSY)) {
			return -ENOTCONN;
		}
		if (csr & NCR5380_CSR_REQ) {
			return csr;
		}
	} while (ncr_waiter_step(&w));

	return -ETIMEDOUT;
}

/* Wait for REQ to drop after ACK (bus free also ends the wait). */
static int ncr_wait_req_low(const struct ncr5380_config *cfg, uint32_t timeout_us)
{
	struct ncr_waiter w;
	uint8_t csr;

	csr = ncr_rd(cfg, NCR5380_CSR);
	if (!(csr & NCR5380_CSR_REQ) || !(csr & NCR5380_CSR_BSY)) {
		return 0;
	}
	ncr_waiter_init(&w, timeout_us, true);
	do {
		csr = ncr_rd(cfg, NCR5380_CSR);
		if (!(csr & NCR5380_CSR_REQ) || !(csr & NCR5380_CSR_BSY)) {
			return 0;
		}
	} while (ncr_waiter_step(&w));

	return -ETIMEDOUT;
}

static inline uint32_t ncr_phase_timeout_us(uint32_t ms)
{
	if (ms == 0) {
		ms = CONFIG_SCSI_NCR5380_PHASE_TIMEOUT_MS;
	}
	return ms * 1000U;
}

/* ---------------------------------------------------------------------- */
/* Bus reset, arbitration, selection                                       */

static void ncr_bus_reset_locked(const struct device *dev)
{
	const struct ncr5380_config *cfg = dev->config;
	struct ncr5380_data *data = dev->data;

	ncr_wr(cfg, NCR5380_MR, 0);
	ncr_wr(cfg, NCR5380_TCR, 0);
	ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_RST);
	k_busy_wait(30); /* >= 25 us reset hold */
	ncr_wr(cfg, NCR5380_ICR, 0);
	(void)ncr_rd(cfg, NCR5380_RPI);
	data->stats.bus_resets++;
	LOG_WRN("SCSI bus reset (%u)", data->stats.bus_resets);
	if (cfg->reset_recovery_ms && !k_is_pre_kernel()) {
		k_msleep(cfg->reset_recovery_ms);
	} else if (cfg->reset_recovery_ms) {
		k_busy_wait(cfg->reset_recovery_ms * 1000U);
	}
}

static int ncr_wait_bus_free(const struct ncr5380_config *cfg)
{
	const uint8_t m = NCR5380_CSR_BSY | NCR5380_CSR_SEL;

	for (int i = 0; i < 2; i++) {
		if (ncr_wait_csr(cfg, m, 0,
				 CONFIG_SCSI_NCR5380_BUS_FREE_TIMEOUT_MS * 1000U, true) < 0) {
			return -EBUSY;
		}
		/* bus settle delay (400 ns), then confirm */
		k_busy_wait(1);
		if ((ncr_rd(cfg, NCR5380_CSR) & m) == 0) {
			return 0;
		}
	}
	return -EBUSY;
}

/*
 * Arbitrate and select @p target without ATN.
 * Sequence per data sheet / scsi_mgr.s:412-480.
 */
static int ncr_arbitrate_select(const struct device *dev, uint8_t target)
{
	const struct ncr5380_config *cfg = dev->config;
	struct ncr5380_data *data = dev->data;
	const uint8_t host_bit = BIT(cfg->host_id);
	const uint8_t higher = (uint8_t)~((host_bit << 1) - 1);
	bool reset_done = false;
	int ret;

	for (int tries = 0; tries < NCR_ARB_TRIES; tries++) {
		unsigned int key;
		uint8_t icr, bus;
		bool aip = false;

		ret = ncr_wait_bus_free(cfg);
		if (ret < 0) {
			if (reset_done) {
				return -EBUSY;
			}
			LOG_WRN("bus not free (csr %02x)", ncr_rd(cfg, NCR5380_CSR));
			ncr_bus_reset_locked(dev);
			reset_done = true;
			continue;
		}

		key = irq_lock();
		ncr_wr(cfg, NCR5380_TCR, 0);
		ncr_wr(cfg, NCR5380_ODR, host_bit);
		ncr_wr(cfg, NCR5380_MR, 0);
		ncr_wr(cfg, NCR5380_MR, NCR5380_MR_ARB);

		for (int i = 0; i < 100; i++) {
			if (ncr_rd(cfg, NCR5380_ICR) & NCR5380_ICR_AIP) {
				aip = true;
				break;
			}
			k_busy_wait(1);
		}
		if (!aip) {
			/* someone took the bus between bus-free and ARB */
			ncr_wr(cfg, NCR5380_MR, 0);
			irq_unlock(key);
			data->stats.arb_lost++;
			continue;
		}

		k_busy_wait(3); /* arbitration delay, 2.2 us */
		icr = ncr_rd(cfg, NCR5380_ICR);
		bus = ncr_rd(cfg, NCR5380_CSD);
		if ((icr & NCR5380_ICR_LA) || (bus & higher)) {
			ncr_wr(cfg, NCR5380_MR, 0);
			irq_unlock(key);
			data->stats.arb_lost++;
			k_busy_wait(50);
			continue;
		}

		/* Won: assert SEL (BSY is held by the chip, latch it in ICR). */
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_BSY | NCR5380_ICR_SEL);
		k_busy_wait(2); /* bus clear + bus settle, 1.2 us */
		if (ncr_rd(cfg, NCR5380_ICR) & NCR5380_ICR_LA) {
			ncr_wr(cfg, NCR5380_ICR, 0);
			ncr_wr(cfg, NCR5380_MR, 0);
			irq_unlock(key);
			data->stats.arb_lost++;
			continue;
		}

		/* Selection phase */
		ncr_wr(cfg, NCR5380_ODR, host_bit | BIT(target));
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_BSY | NCR5380_ICR_SEL | NCR5380_ICR_DBUS);
		ncr_wr(cfg, NCR5380_MR, 0);
		ncr_wr(cfg, NCR5380_SER, 0);
		k_busy_wait(1); /* 2 deskew delays */
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_SEL | NCR5380_ICR_DBUS); /* release BSY */
		irq_unlock(key);

		k_busy_wait(1); /* bus settle before looking for BSY */
		ret = ncr_wait_csr(cfg, NCR5380_CSR_BSY, NCR5380_CSR_BSY,
				   cfg->sel_timeout_ms * 1000U, true);
		if (ret < 0) {
			ncr_wr(cfg, NCR5380_ICR, 0);
			data->stats.sel_timeouts++;
			LOG_DBG("selection timeout, id %u", target);
			return -ENODEV;
		}
		k_busy_wait(1);
		ncr_wr(cfg, NCR5380_ICR, 0); /* release SEL and the data bus */
		return 0;
	}

	LOG_WRN("arbitration failed");
	return -EBUSY;
}

/* ---------------------------------------------------------------------- */
/* Byte movers                                                             */

#if defined(CONFIG_SCSI_NCR5380_FAST_PIO)

/*
 * Fast software handshake. Same bus protocol as the reference loops below
 * (ncr_pio_in_ref / ncr_pio_out_ref), and the same register accesses in
 * the same order per byte:
 *
 *   in:  CSR until BSY&REQ (BSY low = bus free -> stop), phase check,
 *        read CSD, ICR = ACK, CSR until !REQ or !BSY, ICR = 0
 *   out: CSR until BSY&REQ (as above), phase check, ODR = byte,
 *        ICR = DBUS, ICR = DBUS|ACK, CSR until !REQ or !BSY, ICR = 0
 *
 * Only the cost per step differs: the register addresses are computed
 * once, both waits first poll CSR inline for NCR_PIO_SPINS reads and
 * only then fall back to ncr_wait_req() / ncr_wait_req_low(), which run
 * their own full timeout (so a timeout is never shorter than before, only
 * later by the inline spins), and there is no function call per byte.
 */

/* Inline CSR polls per wait before the timed slow path (~5 us each). */
#define NCR_PIO_SPINS 64

static ALWAYS_INLINE int ncr_pio_in_fast(const struct ncr5380_config *cfg, uint8_t *buf,
					 size_t n, int phase, uint32_t tmo_us, bool store)
{
	const mem_addr_t csr_a = cfg->rd_base + ((mem_addr_t)NCR5380_CSR << cfg->shift);
	const mem_addr_t csd_a = cfg->rd_base + ((mem_addr_t)NCR5380_CSD << cfg->shift);
	const mem_addr_t icr_a = cfg->wr_base + ((mem_addr_t)NCR5380_ICR << cfg->shift);
	const uint8_t want = (uint8_t)(phase << 2);
	const uint8_t req_bsy = NCR5380_CSR_REQ | NCR5380_CSR_BSY;
	uint8_t *p = buf;
	size_t left = n;

	while (left != 0U) {
		unsigned int spin = NCR_PIO_SPINS;
		uint8_t csr, b;

		/* wait for REQ while BSY */
		for (;;) {
			csr = ncr5380_io_read8(csr_a);
			if (!(csr & NCR5380_CSR_BSY)) {
				goto out; /* bus free */
			}
			if (csr & NCR5380_CSR_REQ) {
				break;
			}
			if (--spin == 0U) {
				int r = ncr_wait_req(cfg, tmo_us);

				if (r == -ENOTCONN) {
					goto out;
				}
				if (r < 0) {
					return r;
				}
				csr = (uint8_t)r;
				break;
			}
		}
		if ((csr & (NCR5380_CSR_MSG | NCR5380_CSR_CD | NCR5380_CSR_IO)) != want) {
			break;
		}
		b = ncr5380_io_read8(csd_a);
		ncr5380_io_write8(NCR5380_ICR_ACK, icr_a);
		/* wait for REQ to drop (or bus free) */
		spin = NCR_PIO_SPINS;
		while ((ncr5380_io_read8(csr_a) & req_bsy) == req_bsy) {
			if (--spin == 0U) {
				if (ncr_wait_req_low(cfg, tmo_us) < 0) {
					ncr5380_io_write8(0, icr_a);
					return -ETIMEDOUT;
				}
				break;
			}
		}
		ncr5380_io_write8(0, icr_a);
		if (store) {
			*p++ = b;
		}
		left--;
	}
out:
	return (int)(n - left);
}

static ALWAYS_INLINE int ncr_pio_out_fast(const struct ncr5380_config *cfg, const uint8_t *buf,
					  size_t n, int phase, uint32_t tmo_us, bool load)
{
	const mem_addr_t csr_a = cfg->rd_base + ((mem_addr_t)NCR5380_CSR << cfg->shift);
	const mem_addr_t odr_a = cfg->wr_base + ((mem_addr_t)NCR5380_ODR << cfg->shift);
	const mem_addr_t icr_a = cfg->wr_base + ((mem_addr_t)NCR5380_ICR << cfg->shift);
	const uint8_t want = (uint8_t)(phase << 2);
	const uint8_t req_bsy = NCR5380_CSR_REQ | NCR5380_CSR_BSY;
	const uint8_t *p = buf;
	size_t left = n;

	while (left != 0U) {
		unsigned int spin = NCR_PIO_SPINS;
		uint8_t csr;

		for (;;) {
			csr = ncr5380_io_read8(csr_a);
			if (!(csr & NCR5380_CSR_BSY)) {
				goto out;
			}
			if (csr & NCR5380_CSR_REQ) {
				break;
			}
			if (--spin == 0U) {
				int r = ncr_wait_req(cfg, tmo_us);

				if (r == -ENOTCONN) {
					goto out;
				}
				if (r < 0) {
					return r;
				}
				csr = (uint8_t)r;
				break;
			}
		}
		if ((csr & (NCR5380_CSR_MSG | NCR5380_CSR_CD | NCR5380_CSR_IO)) != want) {
			break;
		}
		ncr5380_io_write8(load ? *p++ : 0, odr_a);
		ncr5380_io_write8(NCR5380_ICR_DBUS, icr_a);
		ncr5380_io_write8(NCR5380_ICR_DBUS | NCR5380_ICR_ACK, icr_a);
		spin = NCR_PIO_SPINS;
		while ((ncr5380_io_read8(csr_a) & req_bsy) == req_bsy) {
			if (--spin == 0U) {
				if (ncr_wait_req_low(cfg, tmo_us) < 0) {
					ncr5380_io_write8(0, icr_a);
					return -ETIMEDOUT;
				}
				break;
			}
		}
		ncr5380_io_write8(0, icr_a);
		left--;
	}
out:
	return (int)(n - left);
}

static int ncr_pio_in(const struct ncr5380_config *cfg, uint8_t *buf, size_t n, int phase,
		      uint32_t tmo_us)
{
	if (buf != NULL) {
		return ncr_pio_in_fast(cfg, buf, n, phase, tmo_us, true);
	}
	return ncr_pio_in_fast(cfg, NULL, n, phase, tmo_us, false);
}

static int ncr_pio_out(const struct ncr5380_config *cfg, const uint8_t *buf, size_t n, int phase,
		       uint32_t tmo_us)
{
	if (buf != NULL) {
		return ncr_pio_out_fast(cfg, buf, n, phase, tmo_us, true);
	}
	return ncr_pio_out_fast(cfg, NULL, n, phase, tmo_us, false);
}

#else /* !CONFIG_SCSI_NCR5380_FAST_PIO */

#define ncr_pio_in_ref  ncr_pio_in
#define ncr_pio_out_ref ncr_pio_out

#endif /* CONFIG_SCSI_NCR5380_FAST_PIO */

/*
 * Reference software handshake (the original loop), target -> initiator.
 * Returns bytes moved or -errno.
 */
static int __maybe_unused ncr_pio_in_ref(const struct ncr5380_config *cfg, uint8_t *buf,
					 size_t n, int phase, uint32_t tmo_us)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int csr = ncr_wait_req(cfg, tmo_us);
		uint8_t b;

		if (csr == -ENOTCONN) {
			break;
		}
		if (csr < 0) {
			return csr;
		}
		if (NCR5380_CSR_PHASE(csr) != phase) {
			break;
		}
		b = ncr_rd(cfg, NCR5380_CSD);
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_ACK);
		if (ncr_wait_req_low(cfg, tmo_us) < 0) {
			ncr_wr(cfg, NCR5380_ICR, 0);
			return -ETIMEDOUT;
		}
		ncr_wr(cfg, NCR5380_ICR, 0);
		if (buf != NULL) {
			buf[i] = b;
		}
	}
	return (int)i;
}

/* Reference software handshake, initiator -> target. buf NULL sends zeros. */
static int __maybe_unused ncr_pio_out_ref(const struct ncr5380_config *cfg, const uint8_t *buf,
					  size_t n, int phase, uint32_t tmo_us)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int csr = ncr_wait_req(cfg, tmo_us);

		if (csr == -ENOTCONN) {
			break;
		}
		if (csr < 0) {
			return csr;
		}
		if (NCR5380_CSR_PHASE(csr) != phase) {
			break;
		}
		ncr_wr(cfg, NCR5380_ODR, buf != NULL ? buf[i] : 0);
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_DBUS);
		ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_DBUS | NCR5380_ICR_ACK);
		if (ncr_wait_req_low(cfg, tmo_us) < 0) {
			ncr_wr(cfg, NCR5380_ICR, 0);
			return -ETIMEDOUT;
		}
		ncr_wr(cfg, NCR5380_ICR, 0);
	}
	return (int)i;
}

#if defined(CONFIG_SCSI_NCR5380_PDMA)

/*
 * Wait for DRQ in DMA mode. Returns 1 on DRQ, 0 when the target left
 * @p phase (REQ in another phase) or released the bus, -ETIMEDOUT.
 * BSR.PM alone is not enough: at bus free all phase lines are low, which
 * "matches" DATA OUT.
 */
static int ncr_wait_drq(const struct ncr5380_config *cfg, int phase, uint32_t tmo_us)
{
	struct ncr_waiter w;

	/* Fast path, once per pseudo-DMA byte: DRQ is usually already there. */
	if (ncr_rd(cfg, NCR5380_BSR) & NCR5380_BSR_DRQ) {
		return 1;
	}
	ncr_waiter_init(&w, tmo_us, true);
	do {
		uint8_t csr;

		if (ncr_rd(cfg, NCR5380_BSR) & NCR5380_BSR_DRQ) {
			return 1;
		}
		csr = ncr_rd(cfg, NCR5380_CSR);
		if (!(csr & NCR5380_CSR_BSY)) {
			return 0;
		}
		if ((csr & NCR5380_CSR_REQ) && NCR5380_CSR_PHASE(csr) != phase) {
			return 0;
		}
	} while (ncr_waiter_step(&w));

	return -ETIMEDOUT;
}

/* Let a DMA handshake in flight finish before leaving DMA mode. */
static void ncr_dma_settle(const struct ncr5380_config *cfg)
{
	for (int i = 0; i < 100; i++) {
		if (!(ncr_rd(cfg, NCR5380_BSR) & NCR5380_BSR_ACK)) {
			return;
		}
		k_busy_wait(1);
	}
}

static int ncr_pdma_in(const struct ncr5380_config *cfg, uint8_t *buf, size_t n, bool blind,
		       uint32_t tmo_us)
{
	const mem_addr_t dack = cfg->dack_rd;
	size_t i = 0;
	int ret = 0;

	ncr_wr(cfg, NCR5380_MR, NCR5380_MR_DMA);
	ncr_wr(cfg, NCR5380_SDIR, 0);

	while (i < n) {
		ret = ncr_wait_drq(cfg, SCSI_PHASE_DATA_IN, tmo_us);
		if (ret <= 0) {
			break;
		}
#if defined(CONFIG_SCSI_NCR5380_PDMA_BLIND)
		if (blind) {
			/*
			 * TODO(bus-error recovery, docs/patches.md "Patch 2:
			 * recovery points"): arm the
			 * arch fault-recovery hook here so that a target stall
			 * longer than the glue-logic timeout returns -EIO
			 * instead of a fatal BUS ERROR. Until then this path
			 * is only safe with a target that never stalls inside a
			 * known-length block.
			 */
			size_t left = n - i;

			if (buf != NULL) {
				uint8_t *p = buf + i;

				while (left >= 8) {
					p[0] = ncr5380_io_read8(dack);
					p[1] = ncr5380_io_read8(dack);
					p[2] = ncr5380_io_read8(dack);
					p[3] = ncr5380_io_read8(dack);
					p[4] = ncr5380_io_read8(dack);
					p[5] = ncr5380_io_read8(dack);
					p[6] = ncr5380_io_read8(dack);
					p[7] = ncr5380_io_read8(dack);
					p += 8;
					left -= 8;
				}
				while (left--) {
					*p++ = ncr5380_io_read8(dack);
				}
			} else {
				while (left--) {
					(void)ncr5380_io_read8(dack);
				}
			}
			i = n;
			break;
		}
#else
		ARG_UNUSED(blind);
#endif
		if (buf != NULL) {
			buf[i] = ncr5380_io_read8(dack);
		} else {
			(void)ncr5380_io_read8(dack);
		}
		i++;
	}

	ncr_dma_settle(cfg);
	ncr_wr(cfg, NCR5380_MR, 0);
	return ret < 0 ? ret : (int)i;
}

static int ncr_pdma_out(const struct ncr5380_config *cfg, const uint8_t *buf, size_t n,
			bool blind, uint32_t tmo_us)
{
	const mem_addr_t dack = cfg->dack_wr;
	size_t i = 0;
	int ret = 0;

	ncr_wr(cfg, NCR5380_ICR, NCR5380_ICR_DBUS);
	ncr_wr(cfg, NCR5380_MR, NCR5380_MR_DMA);
	ncr_wr(cfg, NCR5380_SDS, 0);

	while (i < n) {
		ret = ncr_wait_drq(cfg, SCSI_PHASE_DATA_OUT, tmo_us);
		if (ret <= 0) {
			break;
		}
#if defined(CONFIG_SCSI_NCR5380_PDMA_BLIND)
		if (blind) {
			/* TODO(bus-error recovery): see ncr_pdma_in(). */
			for (; i < n; i++) {
				ncr5380_io_write8(buf != NULL ? buf[i] : 0, dack);
			}
			break;
		}
#else
		ARG_UNUSED(blind);
#endif
		ncr5380_io_write8(buf != NULL ? buf[i] : 0, dack);
		i++;
	}

	if (ret > 0) {
		/*
		 * Wait for the last byte's handshake: DRQ again (target wants
		 * more) or a phase change / bus free (docs/scsi-net.md
		 * "Transfer mode on the real Mac").
		 */
		int r = ncr_wait_drq(cfg, SCSI_PHASE_DATA_OUT, 5000);

		if (r < 0) {
			ret = r;
		}
	}
	ncr_dma_settle(cfg);
	ncr_wr(cfg, NCR5380_MR, 0);
	ncr_wr(cfg, NCR5380_ICR, 0);
	return ret < 0 ? ret : (int)i;
}

#endif /* CONFIG_SCSI_NCR5380_PDMA */

static enum scsi_xfer_mode ncr_resolve_mode(const struct ncr5380_config *cfg,
					    enum scsi_xfer_mode mode)
{
	if (!IS_ENABLED(CONFIG_SCSI_NCR5380_PDMA) || !cfg->has_dack) {
		return SCSI_XFER_PIO;
	}
	if (mode == SCSI_XFER_AUTO) {
		return SCSI_XFER_PDMA;
	}
	if (mode == SCSI_XFER_BLIND && !IS_ENABLED(CONFIG_SCSI_NCR5380_PDMA_BLIND)) {
		return SCSI_XFER_PDMA;
	}
	return mode;
}

static int ncr_move_in(const struct ncr5380_config *cfg, void *buf, size_t n,
		       enum scsi_xfer_mode mode, uint32_t tmo_us)
{
	mode = ncr_resolve_mode(cfg, mode);
	ncr_wr(cfg, NCR5380_TCR, SCSI_PHASE_DATA_IN);
#if defined(CONFIG_SCSI_NCR5380_PDMA)
	if (mode != SCSI_XFER_PIO && n > 1U) {
		/*
		 * The last byte goes through PIO: leaving DMA mode right after
		 * the final pseudo-DMA byte can leave its REQ/ACK handshake
		 * unfinished on a real 5380, and the target (BlueSCSI:
		 * "finishRead/finishWrite timeout") then hangs in the data
		 * phase. PIO completes the handshake explicitly.
		 */
		int r = ncr_pdma_in(cfg, buf, n - 1U, mode == SCSI_XFER_BLIND, tmo_us);
		int r2;

		if (r < 0 || (size_t)r < n - 1U) {
			return r;
		}
		r2 = ncr_pio_in(cfg, buf != NULL ? (uint8_t *)buf + r : NULL, 1U,
				SCSI_PHASE_DATA_IN, tmo_us);
		return r2 < 0 ? r2 : r + r2;
	}
#endif
	return ncr_pio_in(cfg, buf, n, SCSI_PHASE_DATA_IN, tmo_us);
}

static int ncr_move_out(const struct ncr5380_config *cfg, const void *buf, size_t n,
			enum scsi_xfer_mode mode, uint32_t tmo_us)
{
	mode = ncr_resolve_mode(cfg, mode);
	ncr_wr(cfg, NCR5380_TCR, SCSI_PHASE_DATA_OUT);
#if defined(CONFIG_SCSI_NCR5380_PDMA)
	if (mode != SCSI_XFER_PIO && n > 1U) {
		/* Last byte through PIO, see ncr_move_in(). */
		int r = ncr_pdma_out(cfg, buf, n - 1U, mode == SCSI_XFER_BLIND, tmo_us);
		int r2;

		if (r < 0 || (size_t)r < n - 1U) {
			return r;
		}
		r2 = ncr_pio_out(cfg, buf != NULL ? (const uint8_t *)buf + r : NULL, 1U,
				 SCSI_PHASE_DATA_OUT, tmo_us);
		return r2 < 0 ? r2 : r + r2;
	}
#endif
	return ncr_pio_out(cfg, buf, n, SCSI_PHASE_DATA_OUT, tmo_us);
}

/* ---------------------------------------------------------------------- */
/* Command execution                                                       */

/* Default data phase: flat buffer, drain extra input, pad extra output. */
static int ncr_default_data(const struct ncr5380_config *cfg, struct scsi_xfer *x, int phase,
			    uint32_t tmo_us)
{
	int r;

	if (x->moved < x->len && x->buf != NULL) {
		if (phase == SCSI_PHASE_DATA_IN) {
			r = ncr_move_in(cfg, (uint8_t *)x->buf + x->moved, x->len - x->moved,
					x->mode, tmo_us);
		} else {
			r = ncr_move_out(cfg, (const uint8_t *)x->buf + x->moved,
					 x->len - x->moved, x->mode, tmo_us);
		}
		if (r < 0) {
			return r;
		}
		x->moved += r;
		return 0;
	}

	/* Target wants more than the buffer holds. */
	if (x->overrun >= NCR_MAX_SLACK) {
		return -EIO;
	}
	if (phase == SCSI_PHASE_DATA_IN) {
		r = ncr_move_in(cfg, NULL, 512, SCSI_XFER_PIO, tmo_us);
	} else {
		r = ncr_move_out(cfg, NULL, 512, SCSI_XFER_PIO, tmo_us);
	}
	if (r < 0) {
		return r;
	}
	x->overrun += r;
	return 0;
}

static int ncr_command(const struct device *dev, struct scsi_xfer *x)
{
	const struct ncr5380_config *cfg = dev->config;
	struct ncr5380_data *data = dev->data;
	const uint32_t tmo_us = ncr_phase_timeout_us(x->timeout_ms);
	bool cb_done = false;
	size_t cdb_pos = 0;
	int ret;

	x->status = SCSI_STATUS_INVALID;
	x->msg = 0xff;
	x->moved = 0;
	x->overrun = 0;

	if (x->target > 7 || x->target == cfg->host_id || x->cdb == NULL || x->cdb_len == 0) {
		return -EINVAL;
	}

	ret = ncr_arbitrate_select(dev, x->target);
	if (ret < 0) {
		ncr_idle(cfg);
		return ret;
	}

	for (;;) {
		int csr = ncr_wait_req(cfg, tmo_us);
		int phase;
		int r = 0;

		if (csr == -ENOTCONN) {
			/* Bus free: the normal end after MESSAGE IN. */
			if (x->status == SCSI_STATUS_INVALID) {
				data->stats.phase_errors++;
				LOG_WRN("id %u: unexpected bus free", x->target);
				ret = -EIO;
			}
			break;
		}
		if (csr < 0) {
			data->stats.timeouts++;
			LOG_WRN("id %u: REQ timeout", x->target);
			ret = -ETIMEDOUT;
			goto reset;
		}

		phase = NCR5380_CSR_PHASE(csr);
		ncr_wr(cfg, NCR5380_TCR, phase);

		switch (phase) {
		case SCSI_PHASE_COMMAND:
			if (cdb_pos >= x->cdb_len) {
				/* target wants a longer CDB than we have */
				data->stats.phase_errors++;
				ret = -EIO;
				goto reset;
			}
			r = ncr_pio_out(cfg, x->cdb + cdb_pos, x->cdb_len - cdb_pos, phase, tmo_us);
			if (r > 0) {
				cdb_pos += r;
			}
			break;

		case SCSI_PHASE_DATA_IN:
		case SCSI_PHASE_DATA_OUT:
			if (x->data_phase != NULL && !cb_done) {
				cb_done = true;
				r = x->data_phase(dev, x, phase);
				if (r > 0) {
					r = 0;
				}
			} else {
				r = ncr_default_data(cfg, x, phase, tmo_us);
			}
			break;

		case SCSI_PHASE_STATUS: {
			uint8_t st;

			r = ncr_pio_in(cfg, &st, 1, phase, tmo_us);
			if (r == 1) {
				x->status = st;
			}
			break;
		}

		case SCSI_PHASE_MSG_IN: {
			uint8_t m;

			r = ncr_pio_in(cfg, &m, 1, phase, tmo_us);
			if (r == 1) {
				x->msg = m;
				if (m != SCSI_MSG_COMMAND_COMPLETE) {
					LOG_DBG("id %u: message %02x", x->target, m);
				}
			}
			break;
		}

		case SCSI_PHASE_MSG_OUT: {
			/* We never assert ATN; answer with NOP anyway. */
			static const uint8_t nop = SCSI_MSG_NOP;

			r = ncr_pio_out(cfg, &nop, 1, phase, tmo_us);
			break;
		}

		default:
			data->stats.phase_errors++;
			LOG_WRN("id %u: bad phase %d", x->target, phase);
			ret = -EIO;
			goto reset;
		}

		if (r < 0) {
			if (r == -ETIMEDOUT) {
				data->stats.timeouts++;
			}
			ret = r;
			goto reset;
		}
	}

	ncr_idle(cfg);
	return ret;

reset:
	ncr_idle(cfg);
	ncr_bus_reset_locked(dev);
	return ret;
}

/* ---------------------------------------------------------------------- */
/* API                                                                     */

static int ncr_api_lock(const struct device *dev, k_timeout_t timeout)
{
	struct ncr5380_data *data = dev->data;

	return k_mutex_lock(&data->lock, timeout);
}

static void ncr_api_unlock(const struct device *dev)
{
	struct ncr5380_data *data = dev->data;

	(void)k_mutex_unlock(&data->lock);
}

static int ncr_api_transfer(const struct device *dev, struct scsi_xfer *x)
{
	struct ncr5380_data *data = dev->data;
	int ret;

	(void)k_mutex_lock(&data->lock, K_FOREVER);
	data->stats.commands++;
	x->sense_valid = false;

	ret = ncr_command(dev, x);
	/* completion time depends on the target's own clock */
	mac_entropy_add_timing(((uint32_t)x->cdb[0] << 8) | x->status);

	if (ret == 0 && x->status == SCSI_STATUS_CHECK_CONDITION) {
		data->stats.check_conditions++;
		if (x->sense != NULL && x->sense_len > 0) {
			uint8_t cdb[6];
			struct scsi_xfer s = {
				.target = x->target,
				.cdb = cdb,
				.cdb_len = 6,
				.dir = SCSI_DIR_IN,
				.buf = x->sense,
				.len = x->sense_len,
				.mode = SCSI_XFER_PIO,
			};

			scsi_cdb6(cdb, SCSI_OP_REQUEST_SENSE, 0, 0, x->sense_len, 0);
			/* REQUEST SENSE allocation length is cdb[4] only */
			cdb[3] = 0;
			memset(x->sense, 0, x->sense_len);
			if (ncr_command(dev, &s) == 0 && s.status == SCSI_STATUS_GOOD) {
				x->sense_valid = true;
			}
		}
	}

	(void)k_mutex_unlock(&data->lock);
	return ret;
}

static int ncr_api_bus_reset(const struct device *dev)
{
	struct ncr5380_data *data = dev->data;

	(void)k_mutex_lock(&data->lock, K_FOREVER);
	ncr_bus_reset_locked(dev);
	(void)k_mutex_unlock(&data->lock);
	return 0;
}

static int ncr_api_wait_phase(const struct device *dev, uint32_t timeout_us)
{
	const struct ncr5380_config *cfg = dev->config;
	int csr = ncr_wait_req(cfg, timeout_us);

	return csr < 0 ? csr : NCR5380_CSR_PHASE(csr);
}

static int ncr_api_data_in(const struct device *dev, void *buf, size_t n,
			   enum scsi_xfer_mode mode)
{
	return ncr_move_in(dev->config, buf, n, mode,
			   ncr_phase_timeout_us(0));
}

static int ncr_api_data_out(const struct device *dev, const void *buf, size_t n,
			    enum scsi_xfer_mode mode)
{
	return ncr_move_out(dev->config, buf, n, mode,
			    ncr_phase_timeout_us(0));
}

static uint8_t ncr_api_host_id(const struct device *dev)
{
	const struct ncr5380_config *cfg = dev->config;

	return cfg->host_id;
}

static const struct scsi_host_stats *ncr_api_stats(const struct device *dev)
{
	struct ncr5380_data *data = dev->data;

	return &data->stats;
}

static const struct scsi_host_api ncr5380_api = {
	.transfer = ncr_api_transfer,
	.bus_reset = ncr_api_bus_reset,
	.lock = ncr_api_lock,
	.unlock = ncr_api_unlock,
	.wait_phase = ncr_api_wait_phase,
	.data_in = ncr_api_data_in,
	.data_out = ncr_api_data_out,
	.host_id = ncr_api_host_id,
	.stats = ncr_api_stats,
};

static int ncr5380_init(const struct device *dev)
{
	const struct ncr5380_config *cfg = dev->config;
	struct ncr5380_data *data = dev->data;

	k_mutex_init(&data->lock);
	/*
	 * Quiesce the chip but do NOT reset the bus: BlueSCSI keeps the
	 * DaynaPORT state across the Mac OS -> Zephyr takeover (docs/boot.md
	 * "What ZBoot does"; mac_rom boot_install.s:517-523 INITSCSI does the
	 * same).
	 */
	ncr_idle(cfg);
	(void)ncr_rd(cfg, NCR5380_RPI);

	LOG_INF("NCR5380 @%lx host id %u%s", (unsigned long)cfg->rd_base, cfg->host_id,
		cfg->has_dack && IS_ENABLED(CONFIG_SCSI_NCR5380_PDMA) ? " pdma" : "");
	return 0;
}

#define NCR_DACK_BASE(inst)                                                                     \
	COND_CODE_1(DT_INST_REG_HAS_IDX(inst, 1), (DT_INST_REG_ADDR_BY_IDX(inst, 1)), (0))

#define NCR5380_DEFINE(inst)                                                                    \
	BUILD_ASSERT(DT_INST_PROP(inst, host_id) <= 7, "host-id must be 0..7");                 \
	static const struct ncr5380_config ncr5380_cfg_##inst = {                               \
		.rd_base = DT_INST_REG_ADDR_BY_IDX(inst, 0),                                    \
		.wr_base = DT_INST_REG_ADDR_BY_IDX(inst, 0) + DT_INST_PROP(inst, write_offset), \
		.dack_rd = NCR_DACK_BASE(inst) + DT_INST_PROP(inst, dack_read_offset),          \
		.dack_wr = NCR_DACK_BASE(inst) + DT_INST_PROP(inst, dack_write_offset),         \
		.has_dack = DT_INST_REG_HAS_IDX(inst, 1),                                         \
		.shift = DT_INST_PROP(inst, reg_shift),                                         \
		.host_id = DT_INST_PROP(inst, host_id),                                         \
		.sel_timeout_ms = DT_INST_PROP(inst, selection_timeout_ms),                     \
		.reset_recovery_ms = DT_INST_PROP(inst, reset_recovery_ms),                     \
	};                                                                                      \
	static struct ncr5380_data ncr5380_data_##inst;                                         \
	DEVICE_DT_INST_DEFINE(inst, ncr5380_init, NULL, &ncr5380_data_##inst,                   \
			      &ncr5380_cfg_##inst, POST_KERNEL, CONFIG_SCSI_INIT_PRIORITY,      \
			      &ncr5380_api);

DT_INST_FOREACH_STATUS_OKAY(NCR5380_DEFINE)
