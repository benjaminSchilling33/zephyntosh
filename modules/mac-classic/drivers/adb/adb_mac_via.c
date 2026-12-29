/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ADB host for the Macintosh SE / Classic: the 68000 talks to the ADB
 * transceiver (342S0440, a PIC1654S) through the VIA shift register (CB1 =
 * clock driven by the transceiver, CB2 = data), the ST0/ST1 state outputs
 * on VIA port B (PB4/PB5) and the transceiver's /INT line on PB3.
 *
 * VIA access only through the board's <mac/via.h> (mac_via_read/write/
 * update/ack); the SR interrupt is the VIA intc's second-level line from the
 * devicetree (interrupts = <MAC_VIA_IRQ_SR>). T1/T2 (system timer) are not
 * used; all timing is k_timer based.
 *
 * Clean-room implementation. Behaviour sources:
 *  - mac_rom se/os/adb_mgr.s (MIT): INITADB :21-32 (PCR = 0, IER = 0x84,
 *    DDRB |= 0x30), FDBSHIFTINT :317-506 (IFR clear first :318, PB3 tested
 *    at each step :336, :380, :406), ADB_STATE0..3 / KBD_SEND_CMD :645-683
 *    (ST1:ST0 on PB5:PB4), ADB_KICK_PIC :686-697 (ACR &= 0xE3, ACR |= 0x1C,
 *    then SR = command), ACR bit 4 cleared to read (:348, :362).
 *  - Snow core/src/mac/adb/transceiver.rs (MIT): protocol of the
 *    transceiver as emulated (state lines, PB3 meaning per phase, Report,
 *    refused command, autopoll, keepalive).
 *  - MAME src/mame/apple/adbmodem.cpp (pinout), mac128.cpp (PB3/PB4/PB5).
 *  - docs/hardware-reference.md "ADB transceiver", docs/adb.md "Protocol".
 *
 * Protocol summary (CPU side):
 *  - Command: ACR = shift out, SR = cmd, ST = 0. SR interrupt when the
 *    transceiver has clocked it in. PB3 low here means "refused, a Report
 *    is pending": read the Report first.
 *  - Talk: then ACR = shift in, ST = 1. Each SR interrupt brings one byte;
 *    toggle ST 1 <-> 2 for the next one. PB3 low with byte 0 = device timed
 *    out, with byte 1 = SRQ from another device, with byte >= 2 = no more
 *    data. Then ST = 3 (idle): the transceiver autopolls this Talk.
 *  - Listen: after the command, SR = data[i] and ST = 1/2 alternating, one
 *    SR interrupt per byte; then ST = 3, the transceiver runs the Listen.
 *  - SendReset/Flush run on the bus right after the command byte; ST = 3.
 *  - Report: while idle, the transceiver autopolls; when the device has
 *    data (or someone requested service) it shifts the autopoll command
 *    byte into SR with PB3 low; the CPU reads the data as for a Talk.
 */

#define DT_DRV_COMPAT apple_mac_adb

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adb.h>
#include <zephyr/drivers/adb/adb_mac_via.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <string.h>

/* VIA register access + interrupt lines: board header (or the test fake) */
#include <mac/via.h>
#include <mac/entropy.h>

LOG_MODULE_REGISTER(adb_mac_via, CONFIG_ADB_LOG_LEVEL);

/* Transceiver states on ST1:ST0 */
#define ST_CMD  0
#define ST_EVEN 1
#define ST_ODD  2
#define ST_IDLE 3

/* SendReset holds the bus low for 3 ms (IM V ch. 20) */
#define RESET_BUS_MS 3

/*
 * Timer periods as compile-time tick counts. K_MSEC() of a value only known
 * at run time converts with 64-bit multiply/divide (__muldi3/__udivdi3 on
 * the 68000, several thousand cycles); these constants fold at build time.
 */
#define STEP_TIMEOUT   K_MSEC(CONFIG_ADB_MAC_VIA_STEP_TIMEOUT_MS)
#define SETTLE_TIMEOUT K_MSEC(CONFIG_ADB_MAC_VIA_SETTLE_MS)
#define RESET_SETTLE_TIMEOUT K_MSEC(RESET_BUS_MS + CONFIG_ADB_MAC_VIA_SETTLE_MS)

enum host_state {
	HS_IDLE,   /* ST = 3, nothing in flight (Report possible) */
	HS_CMD,    /* command byte being clocked out */
	HS_RX,     /* reading Talk / Report data */
	HS_TX,     /* writing Listen data */
	HS_SETTLE, /* ST = 3, transceiver busy on the bus (Listen/Flush/Reset) */
};

enum xfer_origin {
	ORG_USER,   /* adb_transfer() caller */
	ORG_POLL,   /* host poll: periodic, SRQ scan, autopoll re-arm */
	ORG_REPORT, /* unsolicited autopoll Report from the transceiver */
};

struct xfer {
	uint8_t cmd;
	uint8_t origin;
	uint8_t len; /* tx length (Listen) or rx length */
	uint8_t data[ADB_MAX_DATA];
	int status;
};

#define RING_SIZE 8

struct poll_rec {
	uint8_t addr;
	uint8_t len;
	uint8_t data[ADB_MAX_DATA];
};

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one ADB transceiver per VIA");

/*
 * VIA bits used (mac/via.h; docs/hardware-reference.md "VIA", mac_rom
 * include/hwregs.inc)
 */
#define PB_ST_MASK   (MAC_VIA_PB_ADB_ST0 | MAC_VIA_PB_ADB_ST1)
#define PB_ST_SHIFT  4
#define SR_IRQ_BIT   BIT(MAC_VIA_IRQ_SR)
#define IER_SET      0x80
/* ACR bits 4..2: shift register mode (bits 7..5 belong to the timers) */
#define ACR_SR_MASK    0x1C
#define ACR_SR_IN_EXT  0x0C /* 011: shift in under external clock (CB1) */
#define ACR_SR_OUT_EXT 0x1C /* 111: shift out under external clock */

BUILD_ASSERT(MAC_VIA_PB_ADB_ST0 == BIT(PB_ST_SHIFT) && MAC_VIA_PB_ADB_ST1 == BIT(PB_ST_SHIFT + 1),
	     "ST1:ST0 must be adjacent");

struct adb_mac_config {
	void (*irq_config)(void);
	uint16_t poll_interval_ms;
};

struct adb_mac_data {
	const struct device *dev;
	struct k_spinlock lock;

	/* transaction engine (protected by lock) */
	enum host_state state;
	struct xfer cur;
	uint8_t idx;
	uint8_t st;
	bool rx_timeout;
	bool rx_srq;
	struct k_timer step_timer;
	/*
	 * Step watchdog without timer restarts per byte or per transaction:
	 * transaction starts and sr_isr bump steps, step_timer_expired()
	 * compares it with the count it saw last time (see arm_step_watchdog).
	 */
	uint8_t steps;
	uint8_t steps_seen;
	bool timer_armed; /* step_timer is running (watchdog or settle) */

	/* user transaction */
	struct k_mutex user_mtx;
	struct k_sem user_done;
	struct xfer user;
	bool user_pending;  /* queued, not started */
	bool user_active;   /* in flight */
	bool user_abandoned;

	/* polling */
	bool paused;
	bool poll_due;
	bool srq_scanning;
	bool srq_found;
	bool srq_backoff;
	uint16_t srq_scan;
	uint16_t autopoll_mask;
	uint8_t autopoll_cmd; /* Talk the transceiver autopolls, 0 = unknown/none */
	struct k_timer poll_timer;

	/* devices */
	uint16_t present;
	bool enumerated;
	uint8_t handler_id[ADB_NUM_ADDR];
	adb_poll_handler_t handler[ADB_NUM_ADDR];
	void *handler_data[ADB_NUM_ADDR];

	/* poll data ISR -> work queue */
	struct poll_rec ring[RING_SIZE];
	uint8_t ring_head;
	uint8_t ring_tail;
	struct k_work dispatch_work;
	struct k_work_delayable start_work;

	struct adb_mac_via_stats stats;
};

/* ---------------------------------------------------------------- VIA -- */

/*
 * ORB and ACR are shared with the RTC, sound, SCSI-mask and timer code:
 * always read-modify-write them with mac_via_update() (atomic).
 */
static ALWAYS_INLINE void set_st(const struct device *dev, uint8_t st)
{
	struct adb_mac_data *data = dev->data;

	data->st = st;
	(void)mac_via_update(MAC_VIA_ORB, PB_ST_MASK, (uint8_t)(st << PB_ST_SHIFT));
}

static inline void sr_mode_out(void)
{
	/* ADB_KICK_PIC (adb_mgr.s:686-697): clear the mode bits first, then set 111 */
	(void)mac_via_update(MAC_VIA_ACR, ACR_SR_MASK, 0);
	(void)mac_via_update(MAC_VIA_ACR, 0, ACR_SR_OUT_EXT);
}

static ALWAYS_INLINE void sr_mode_in(void)
{
	(void)mac_via_update(MAC_VIA_ACR, ACR_SR_MASK, ACR_SR_IN_EXT);
}

/* PB3 = transceiver /INT (low = asserted) */
static inline bool int_asserted(void)
{
	return (mac_via_read(MAC_VIA_ORB) & MAC_VIA_PB_ADB_INT) == 0U;
}

static inline bool sr_irq_pending(void)
{
	return (mac_via_read(MAC_VIA_IFR) & SR_IRQ_BIT) != 0U;
}

/* -------------------------------------------------------------- engine -- */

static void kick(const struct device *dev);

/*
 * Step watchdog, armed at the start of a transaction (command or Report).
 *
 * Starting or stopping a k_timer is a timeout-queue removal plus insertion
 * (with 64-bit tick arithmetic, ~2000 cycles on the 68000), and the host
 * polls every 16 ms with four shift-register interrupts per poll. So the
 * timer is not restarted per byte, nor stopped when a transaction ends:
 * starts and bytes only increment data->steps, and step_timer_expired()
 * re-arms itself while a transaction makes progress and lets the timer
 * lapse once the engine is idle. A transaction that makes no step for a
 * whole STEP_TIMEOUT is aborted, one to two STEP_TIMEOUTs after its last
 * step (it was exactly one before). ADB bus timing is not affected: the
 * transceiver clocks the bytes, the watchdog only bounds how long we wait.
 */
static void arm_step_watchdog(struct adb_mac_data *data)
{
	data->steps++;
	if (!data->timer_armed) {
		/* fresh period: abort if nothing happens for STEP_TIMEOUT */
		data->steps_seen = data->steps;
		data->timer_armed = true;
		k_timer_start(&data->step_timer, STEP_TIMEOUT, K_NO_WAIT);
	}
	/* else: the pending expiry sees the new count and re-arms */
}

/* One more transceiver step of the current transaction (lock held). */
static inline void step_done(struct adb_mac_data *data)
{
	data->steps++;
}

/* Clock out a command byte; cur.len/cur.data are set by the caller. Lock held. */
static void start_cmd(const struct device *dev, uint8_t cmd, uint8_t origin)
{
	struct adb_mac_data *data = dev->data;

	data->cur.cmd = cmd;
	data->cur.origin = origin;
	data->cur.status = 0;
	data->idx = 0;
	data->rx_timeout = false;
	data->rx_srq = false;
	data->state = HS_CMD;
	data->stats.transactions++;

	sr_mode_out();
	mac_via_write(MAC_VIA_SR, cmd);
	set_st(dev, ST_CMD);
	arm_step_watchdog(data);
	LOG_DBG("cmd %02x (%s)", cmd, origin == ORG_USER ? "user" : "poll");
}

/* Host poll (Talk, no data): no struct copy, unlike the user path. */
static void start_poll(const struct device *dev, uint8_t cmd)
{
	struct adb_mac_data *data = dev->data;

	data->cur.len = 0;
	start_cmd(dev, cmd, ORG_POLL);
}

static void start_xfer(const struct device *dev, const struct xfer *x)
{
	struct adb_mac_data *data = dev->data;

	data->cur.len = x->len;
	memcpy(data->cur.data, x->data, sizeof(data->cur.data));
	start_cmd(dev, x->cmd, x->origin);
}

static void enter_settle(const struct device *dev, k_timeout_t settle)
{
	struct adb_mac_data *data = dev->data;

	data->state = HS_SETTLE;
	data->timer_armed = true;
	k_timer_start(&data->step_timer, settle, K_NO_WAIT);
}

static void begin_report(const struct device *dev, uint8_t sr_byte)
{
	struct adb_mac_data *data = dev->data;

	/*
	 * The transceiver sends the command byte of its autopoll (Snow
	 * transceiver.rs send_report()); prefer what we know it is polling.
	 */
	data->cur.cmd = data->autopoll_cmd ? data->autopoll_cmd : sr_byte;
	data->cur.origin = ORG_REPORT;
	data->cur.len = 0;
	data->cur.status = 0;
	data->idx = 0;
	data->rx_timeout = false;
	data->rx_srq = false;
	data->state = HS_RX;
	data->stats.reports++;
	set_st(dev, ST_EVEN);
	arm_step_watchdog(data);
}

static void ring_push(const struct device *dev, uint8_t addr, const uint8_t *buf, uint8_t len)
{
	struct adb_mac_data *data = dev->data;
	uint8_t next = (uint8_t)((data->ring_head + 1U) % RING_SIZE);

	if (next == data->ring_tail) {
		data->stats.overruns++;
		return;
	}
	data->ring[data->ring_head].addr = addr;
	data->ring[data->ring_head].len = len;
	memcpy(data->ring[data->ring_head].data, buf, len);
	data->ring_head = next;
	k_work_submit(&data->dispatch_work);
}

static uint16_t srq_candidates(struct adb_mac_data *data)
{
	uint16_t c = data->present | data->autopoll_mask;

	return c & (uint16_t)~BIT(0); /* address 0 is the host */
}

/* A Talk (user, poll or report) has finished. Called with the lock held. */
static void talk_done(const struct device *dev)
{
	struct adb_mac_data *data = dev->data;
	struct xfer *x = &data->cur;
	uint8_t addr = ADB_CMD_ADDR(x->cmd);
	bool got = x->len >= 2U;

	if (x->origin != ORG_REPORT) {
		/* the transceiver now autopolls this Talk */
		data->autopoll_cmd = x->cmd;
	}
	if (data->rx_srq) {
		data->stats.srqs++;
	}
	if (!got) {
		data->stats.no_reply++;
	}

	if (x->origin == ORG_USER) {
		data->user_active = false;
		data->user = *x;
		if (!data->user_abandoned) {
			k_sem_give(&data->user_done);
		}
	} else if (got && ADB_CMD_REG(x->cmd) == 0U) {
		ring_push(dev, addr, x->data, x->len);
	}

	/* SRQ scan bookkeeping (IM V ch. 20: poll each device until one answers) */
	if (data->srq_scanning) {
		data->srq_scan &= (uint16_t)~BIT(addr);
		data->srq_found |= got && ADB_CMD_REG(x->cmd) == 0U;
		if (data->srq_scan == 0U) {
			data->srq_scanning = false;
			if (!data->srq_found) {
				/* nobody had data: don't hammer the bus */
				data->srq_backoff = true;
			}
		}
	}
	if (data->rx_srq && !data->srq_scanning && !data->srq_backoff) {
		data->srq_scan = srq_candidates(data) & (uint16_t)~BIT(addr);
		data->srq_found = false;
		data->srq_scanning = data->srq_scan != 0U;
		if (!data->srq_scanning) {
			data->srq_backoff = true;
		}
	}
}

static void finish_simple(const struct device *dev, int status)
{
	struct adb_mac_data *data = dev->data;

	if (data->cur.origin == ORG_USER) {
		data->user_active = false;
		data->user = data->cur;
		data->user.status = status;
		data->user.len = 0;
		if (!data->user_abandoned) {
			k_sem_give(&data->user_done);
		}
	}
}

/*
 * VIA SR interrupt (second-level line MAC_VIA_IRQ_SR of the VIA intc).
 * Must clear its own IFR flag (mac/via.h).
 */
static void sr_isr(const void *arg)
{
	const struct device *dev = arg;
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	bool intr;
	uint8_t b;

	if (!sr_irq_pending()) {
		/* level already gone (handled in an earlier round) */
		k_spin_unlock(&data->lock, key);
		return;
	}

	/* FDBSHIFTINT clears the SR flag first (adb_mgr.s:318) */
	mac_via_write(MAC_VIA_IFR, SR_IRQ_BIT);
	intr = int_asserted();
	data->stats.interrupts++;
	step_done(data);
	/*
	 * The transceiver's timing is not derived from the Mac crystal. Sample
	 * it once per transaction (command byte taken, or a Report starting),
	 * not on every byte: the bytes of one transaction add little, and the
	 * sample costs ~550 cycles in an interrupt that comes ~240 times/s.
	 */
	if (data->state != HS_RX && data->state != HS_TX) {
		mac_entropy_add_timing(((uint32_t)data->state << 1) | (intr ? 1U : 0U));
	}

	switch (data->state) {
	case HS_IDLE:
	case HS_SETTLE:
		b = mac_via_read(MAC_VIA_SR);
		if (intr) {
			begin_report(dev, b);
		} else {
			/* keepalive re-send or stray interrupt: nothing to do */
			data->stats.spurious++;
		}
		break;

	case HS_CMD:
		if (intr) {
			/* refused: a Report is waiting, read it first */
			data->stats.refused++;
			sr_mode_in();
			b = mac_via_read(MAC_VIA_SR);
			if (data->cur.origin == ORG_USER) {
				data->user_active = false;
				data->user_pending = true; /* retry after the Report */
			}
			begin_report(dev, b);
			break;
		}
		if (ADB_CMD_IS_TALK(data->cur.cmd)) {
			sr_mode_in();
			(void)mac_via_read(MAC_VIA_SR);
			data->state = HS_RX;
			data->idx = 0;
			set_st(dev, ST_EVEN);
		} else if (ADB_CMD_IS_LISTEN(data->cur.cmd)) {
			mac_via_write(MAC_VIA_SR, data->cur.data[0]);
			data->idx = 1;
			data->state = HS_TX;
			set_st(dev, ST_EVEN);
		} else {
			/* SendReset, Flush (and reserved): run on the bus now */
			bool reset = ADB_CMD_IS_RESET(data->cur.cmd);

			sr_mode_in();
			(void)mac_via_read(MAC_VIA_SR);
			set_st(dev, ST_IDLE);
			if (reset) {
				/* the transceiver restarts and forgets its autopoll */
				data->autopoll_cmd = 0;
			}
			finish_simple(dev, 0);
			enter_settle(dev, reset ? RESET_SETTLE_TIMEOUT : SETTLE_TIMEOUT);
		}
		break;

	case HS_RX: {
		bool end = false;

		b = mac_via_read(MAC_VIA_SR);
		if (data->idx == 0U) {
			data->rx_timeout = intr;
			data->cur.data[data->idx++] = b;
		} else if (data->idx == 1U) {
			data->rx_srq = intr;
			data->cur.data[data->idx++] = b;
		} else if (intr) {
			end = true;
		} else {
			data->cur.data[data->idx++] = b;
		}
		if (data->idx >= ADB_MAX_DATA) {
			end = true;
		}
		if (!end) {
			set_st(dev, data->st == ST_EVEN ? ST_ODD : ST_EVEN);
			break;
		}
		set_st(dev, ST_IDLE);
		/* the step watchdog lapses on its own (arm_step_watchdog) */
		data->state = HS_IDLE;
		data->cur.len = data->rx_timeout ? 0 : data->idx;
		data->cur.status = data->rx_timeout ? -ENODEV : 0;
		talk_done(dev);
		kick(dev);
		break;
	}

	case HS_TX:
		if (data->idx < data->cur.len) {
			mac_via_write(MAC_VIA_SR, data->cur.data[data->idx++]);
			set_st(dev, data->st == ST_EVEN ? ST_ODD : ST_EVEN);
			break;
		}
		/* all data in: going idle makes the transceiver run the Listen */
		sr_mode_in();
		set_st(dev, ST_IDLE);
		finish_simple(dev, 0);
		enter_settle(dev, SETTLE_TIMEOUT);
		break;
	}

	k_spin_unlock(&data->lock, key);
}

static void step_timer_expired(struct k_timer *timer)
{
	struct adb_mac_data *data = CONTAINER_OF(timer, struct adb_mac_data, step_timer);
	const struct device *dev = data->dev;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	data->timer_armed = false;
	switch (data->state) {
	case HS_SETTLE:
		data->state = HS_IDLE;
		kick(dev);
		break;
	case HS_CMD:
	case HS_RX:
	case HS_TX:
		/*
		 * A pending SR interrupt is progress too: the transceiver has
		 * clocked a byte and waits for us. This happens when interrupts
		 * were locked for several ticks and the system timer announces
		 * the missed ticks at once (drivers/timer/mac_via_timer.c): the
		 * watchdog then expires, possibly twice, before sr_isr could run.
		 */
		if (data->steps != data->steps_seen || sr_irq_pending()) {
			/* progress in the last period: watch for another one */
			data->steps_seen = data->steps;
			data->timer_armed = true;
			k_timer_start(&data->step_timer, STEP_TIMEOUT, K_NO_WAIT);
			break;
		}
		LOG_WRN("transceiver timeout in state %d, cmd %02x byte %u", data->state,
			data->cur.cmd, data->idx);
		data->stats.aborts++;
		sr_mode_in();
		(void)mac_via_read(MAC_VIA_SR);
		mac_via_write(MAC_VIA_IFR, SR_IRQ_BIT);
		set_st(dev, ST_IDLE);
		data->autopoll_cmd = 0;
		if (data->cur.origin == ORG_USER) {
			finish_simple(dev, -ETIMEDOUT);
		}
		data->srq_scanning = false;
		enter_settle(dev, SETTLE_TIMEOUT);
		break;
	default:
		break;
	}
	k_spin_unlock(&data->lock, key);
}

/*
 * Index of the lowest set bit of a non-zero 16-bit mask. find_lsb_set() is a
 * libgcc call (__ffssi2) on the 68000; ADB addresses are 1..15 and the
 * keyboard (2) is usually first, so a short loop is cheaper.
 */
static inline uint8_t lowest_bit(uint16_t m)
{
	uint8_t i = 0;

	while ((m & 1U) == 0U) {
		m >>= 1;
		i++;
	}
	return i;
}

static uint8_t primary_addr(struct adb_mac_data *data)
{
	uint16_t m = data->autopoll_mask;

	if (data->enumerated) {
		m &= data->present;
	}
	m &= (uint16_t)~BIT(0);
	return m ? lowest_bit(m) : 0U;
}

/* Start the next transaction if the engine is idle. Lock held. */
static void kick(const struct device *dev)
{
	struct adb_mac_data *data = dev->data;
	uint8_t prim;

	if (data->state != HS_IDLE) {
		return;
	}
	if (sr_irq_pending()) {
		/* a Report byte is waiting; the ISR will call us again */
		return;
	}
	if (data->user_pending) {
		data->user_pending = false;
		data->user_active = true;
		start_xfer(dev, &data->user);
		return;
	}
	if (data->paused) {
		return;
	}
	if (data->srq_scanning && data->srq_scan != 0U) {
		start_poll(dev, ADB_CMD_TALK(lowest_bit(data->srq_scan), 0));
		return;
	}
	prim = primary_addr(data);
	if (prim == 0U) {
		data->poll_due = false;
		return;
	}
	if (data->poll_due || data->autopoll_cmd != ADB_CMD_TALK(prim, 0)) {
		/* periodic poll, or point the transceiver's autopoll back to it */
		data->poll_due = false;
		start_poll(dev, ADB_CMD_TALK(prim, 0));
	}
}

static void poll_timer_expired(struct k_timer *timer)
{
	struct adb_mac_data *data = CONTAINER_OF(timer, struct adb_mac_data, poll_timer);
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	data->poll_due = true;
	data->srq_backoff = false;
	kick(data->dev);
	k_spin_unlock(&data->lock, key);
}

static void dispatch_work_handler(struct k_work *work)
{
	struct adb_mac_data *data = CONTAINER_OF(work, struct adb_mac_data, dispatch_work);

	for (;;) {
		struct poll_rec rec;
		adb_poll_handler_t h;
		void *ud;
		k_spinlock_key_t key = k_spin_lock(&data->lock);

		if (data->ring_tail == data->ring_head) {
			k_spin_unlock(&data->lock, key);
			break;
		}
		rec = data->ring[data->ring_tail];
		data->ring_tail = (uint8_t)((data->ring_tail + 1U) % RING_SIZE);
		h = data->handler[rec.addr & 0xFU];
		ud = data->handler_data[rec.addr & 0xFU];
		k_spin_unlock(&data->lock, key);

		if (h != NULL) {
			h(data->dev, rec.addr, rec.data, rec.len, ud);
		} else {
			LOG_DBG("dropped data from addr %u", rec.addr);
		}
	}
}

/* ----------------------------------------------------------------- API -- */

static int adb_mac_transfer(const struct device *dev, uint8_t cmd, const uint8_t *tx,
			    size_t tx_len, uint8_t *rx, size_t *rx_len, k_timeout_t timeout)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key;
	int ret;

	if (k_is_in_isr()) {
		return -EWOULDBLOCK;
	}
	if (ADB_CMD_IS_LISTEN(cmd) && (tx == NULL || tx_len < 2U || tx_len > ADB_MAX_DATA)) {
		return -EINVAL;
	}
	if (k_mutex_lock(&data->user_mtx, timeout) != 0) {
		return -EBUSY;
	}

	k_sem_reset(&data->user_done);
	key = k_spin_lock(&data->lock);
	memset(&data->user, 0, sizeof(data->user));
	data->user.cmd = cmd;
	data->user.origin = ORG_USER;
	if (ADB_CMD_IS_LISTEN(cmd)) {
		memcpy(data->user.data, tx, tx_len);
		data->user.len = (uint8_t)tx_len;
	}
	data->user_abandoned = false;
	data->user_pending = true;
	kick(dev);
	k_spin_unlock(&data->lock, key);

	ret = k_sem_take(&data->user_done, timeout);

	key = k_spin_lock(&data->lock);
	if (ret != 0) {
		/* still queued: withdraw it; in flight: drop its result */
		data->user_pending = false;
		data->user_abandoned = true;
		ret = -ETIMEDOUT;
	} else {
		ret = data->user.status;
		if (ADB_CMD_IS_TALK(cmd) && rx_len != NULL) {
			size_t n = MIN((size_t)data->user.len, (rx != NULL) ? *rx_len : 0U);

			if (rx != NULL) {
				memcpy(rx, data->user.data, n);
			}
			*rx_len = (ret == 0) ? n : 0U;
		}
	}
	k_spin_unlock(&data->lock, key);
	if (ret != 0 && rx_len != NULL && ADB_CMD_IS_TALK(cmd)) {
		*rx_len = 0;
	}

	k_mutex_unlock(&data->user_mtx);
	return ret;
}

static int adb_mac_register_poll_handler(const struct device *dev, uint8_t addr,
					 adb_poll_handler_t handler, void *user_data)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key;
	int ret = 0;

	if (addr == 0U || addr >= ADB_NUM_ADDR) {
		return -EINVAL;
	}
	key = k_spin_lock(&data->lock);
	if (data->handler[addr] != NULL && handler != NULL) {
		ret = -EBUSY;
	} else {
		data->handler[addr] = handler;
		data->handler_data[addr] = user_data;
		if (handler != NULL) {
			data->autopoll_mask |= BIT(addr);
		} else {
			data->autopoll_mask &= (uint16_t)~BIT(addr);
		}
		kick(dev);
	}
	k_spin_unlock(&data->lock, key);
	return ret;
}

static int adb_mac_set_autopoll(const struct device *dev, uint16_t mask)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	data->autopoll_mask = mask & (uint16_t)~BIT(0);
	kick(dev);
	k_spin_unlock(&data->lock, key);
	return 0;
}

static int adb_mac_get_device_info(const struct device *dev, uint8_t addr,
				   struct adb_device_info *info)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key;

	if (addr >= ADB_NUM_ADDR || info == NULL) {
		return -EINVAL;
	}
	key = k_spin_lock(&data->lock);
	info->addr = addr;
	info->present = (data->present & BIT(addr)) != 0U;
	info->handler_id = data->handler_id[addr];
	k_spin_unlock(&data->lock, key);
	return info->present ? 0 : -ENODEV;
}

static int adb_mac_enumerate(const struct device *dev, k_timeout_t timeout)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key;
	uint16_t present = 0;
	uint8_t hid[ADB_NUM_ADDR] = { 0 };
	int found = 0;
	int ret;

	ARG_UNUSED(timeout);

	key = k_spin_lock(&data->lock);
	data->paused = true;
	data->srq_scanning = false;
	k_spin_unlock(&data->lock, key);

	ret = adb_mac_transfer(dev, ADB_CMD_SENDRESET, NULL, 0, NULL, NULL, K_MSEC(200));
	if (ret != 0) {
		LOG_ERR("SendReset failed (%d)", ret);
		goto out;
	}

	for (uint8_t a = 1; a < ADB_NUM_ADDR; a++) {
		uint8_t r3[ADB_MAX_DATA];
		size_t len = sizeof(r3);

		ret = adb_mac_transfer(dev, ADB_CMD_TALK(a, 3), NULL, 0, r3, &len, K_MSEC(200));
		if (ret == -ENODEV) {
			continue;
		}
		if (ret != 0) {
			LOG_ERR("Talk R3 to %u failed (%d)", a, ret);
			goto out;
		}
		present |= BIT(a);
		hid[a] = r3[1];
		found++;
		LOG_INF("device at %u: R3 %02x %02x (handler %u)", a, r3[0], r3[1], r3[1]);
	}
	ret = found;

out:
	key = k_spin_lock(&data->lock);
	if (ret >= 0) {
		data->present = present;
		memcpy(data->handler_id, hid, sizeof(hid));
		data->enumerated = true;
	}
	data->paused = false;
	data->srq_backoff = false;
	kick(dev);
	k_spin_unlock(&data->lock, key);
	return ret;
}

static const struct adb_driver_api adb_mac_api = {
	.transfer = adb_mac_transfer,
	.register_poll_handler = adb_mac_register_poll_handler,
	.set_autopoll = adb_mac_set_autopoll,
	.get_device_info = adb_mac_get_device_info,
	.enumerate = adb_mac_enumerate,
};

int adb_mac_via_get_stats(const struct device *dev, struct adb_mac_via_stats *stats)
{
	struct adb_mac_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	*stats = data->stats;
	k_spin_unlock(&data->lock, key);
	return 0;
}

static void start_work_handler(struct k_work *work)
{
	struct k_work_delayable *dw = k_work_delayable_from_work(work);
	struct adb_mac_data *data = CONTAINER_OF(dw, struct adb_mac_data, start_work);
	const struct device *dev = data->dev;
	const struct adb_mac_config *cfg = dev->config;

	if (IS_ENABLED(CONFIG_ADB_MAC_VIA_ENUMERATE)) {
		int n = adb_mac_enumerate(dev, K_MSEC(1000));

		if (n < 0) {
			LOG_ERR("ADB enumeration failed (%d)", n);
		} else {
			LOG_INF("ADB: %d device(s), present mask %04x", n, data->present);
		}
	} else {
		k_spinlock_key_t key = k_spin_lock(&data->lock);

		data->paused = false;
		kick(dev);
		k_spin_unlock(&data->lock, key);
	}
	if (cfg->poll_interval_ms != 0U) {
		k_timer_start(&data->poll_timer, K_MSEC(cfg->poll_interval_ms),
			      K_MSEC(cfg->poll_interval_ms));
	}
}

static int adb_mac_init(const struct device *dev)
{
	const struct adb_mac_config *cfg = dev->config;
	struct adb_mac_data *data = dev->data;

	data->dev = dev;
	data->state = HS_IDLE;
	data->paused = true; /* until the start work has run */
	k_mutex_init(&data->user_mtx);
	k_sem_init(&data->user_done, 0, 1);
	k_timer_init(&data->step_timer, step_timer_expired, NULL);
	k_timer_init(&data->poll_timer, poll_timer_expired, NULL);
	k_work_init(&data->dispatch_work, dispatch_work_handler);
	k_work_init_delayable(&data->start_work, start_work_handler);

	/*
	 * Hardware set-up as INITADB (adb_mgr.s:21-32) / docs/adb.md "Use of
	 * the VIA":
	 * SR interrupt off, PB4/PB5 outputs and PB3 input, state 3 (idle),
	 * SR in shift-in mode, stale byte and flag dropped.
	 */
	mac_via_write(MAC_VIA_IER, SR_IRQ_BIT);
	(void)mac_via_update(MAC_VIA_DDRB, MAC_VIA_PB_ADB_INT, PB_ST_MASK);
	set_st(dev, ST_IDLE);
	sr_mode_in();
	(void)mac_via_read(MAC_VIA_SR);
	mac_via_ack(MAC_VIA_IRQ_SR);

	/*
	 * IRQ_CONNECT + irq_enable on the devicetree line; on the Mac the VIA
	 * interrupt controller sets IER bit 2 for us. Set it explicitly too
	 * (as INITADB does), which also covers the fake VIA in tests.
	 */
	cfg->irq_config();
	mac_via_write(MAC_VIA_IER, IER_SET | SR_IRQ_BIT);

	/* enumerate once the device drivers have registered (after boot) */
	k_work_schedule(&data->start_work, K_MSEC(1));
	return 0;
}

#define ADB_MAC_INIT(n)                                                                        \
	static void adb_mac_irq_config_##n(void)                                               \
	{                                                                                      \
		IRQ_CONNECT(DT_INST_IRQN(n), 0, sr_isr, DEVICE_DT_INST_GET(n), 0);             \
		irq_enable(DT_INST_IRQN(n));                                                   \
	}                                                                                      \
	static const struct adb_mac_config adb_mac_config_##n = {                              \
		.irq_config = adb_mac_irq_config_##n,                                          \
		.poll_interval_ms = DT_INST_PROP(n, poll_interval_ms),                         \
	};                                                                                     \
	static struct adb_mac_data adb_mac_data_##n;                                           \
	DEVICE_DT_INST_DEFINE(n, adb_mac_init, NULL, &adb_mac_data_##n, &adb_mac_config_##n,   \
			      POST_KERNEL, CONFIG_ADB_INIT_PRIORITY, &adb_mac_api);

DT_INST_FOREACH_STATUS_OKAY(ADB_MAC_INIT)
