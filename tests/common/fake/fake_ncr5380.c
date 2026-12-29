/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * NCR 5380 + SCSI bus + target state machine (test model).
 *
 * Register semantics follow the NCR 5380 data sheet / MAME ncr5380.cpp;
 * address decoding follows the Mac SE/Classic (docs/hardware-reference.md
 * "NCR 5380"): read reg n at
 * base + (n << shift), write at base + (n << shift) + write_offset, DACK
 * read at dack + 0x60, DACK write at dack + 0x01. Every other address counts
 * as a bad access.
 *
 * The model is driven entirely by the driver's register accesses. Target
 * delays are counted in accesses ("ticks"). Each access runs with
 * interrupts locked, so threads (RX thread vs. test thread) see a
 * consistent model.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <mac/ncr5380_regs.h>
#include <mac/scsi.h>
#include "fake_scsi.h"

enum tstate {
	TS_FREE,
	TS_SELECTING,
	TS_WAIT_SEL_DROP,
	TS_CMD,
	TS_DIN,
	TS_DOUT,
	TS_STATUS,
	TS_MSGIN,
	TS_BADPHASE,
};

static struct {
	mem_addr_t regs, dack;
	uint8_t shift, wofs;
	uint16_t drofs, dwofs;

	uint8_t odr, icr, mr, tcr;
	bool dma_recv, dma_send;
	bool arb_bsy, aip, la;
	int lose_arb;
	bool stuck_bsy;
	bool rst;

	struct fake_target *targets[8];
	struct fake_target *cur;
	enum tstate st;
	bool t_bsy, t_req;
	uint8_t t_phase;
	uint8_t t_data;
	uint32_t delay;      /* ticks until the pending REQ/BSY */
	bool req_pending;
	bool hs_pending;     /* REQ/ACK handshake in progress (PIO) */
	uint8_t latched;

	uint8_t cdb[16];
	int cdb_len, cdb_need;
	size_t din_pos;
	uint32_t data_bytes;

	struct fake_bus_stats stats;
} B;

/* ---------------------------------------------------------------------- */

static bool init_bsy(void)
{
	return (B.icr & NCR5380_ICR_BSY) || B.arb_bsy;
}

static bool init_sel(void)
{
	return (B.icr & NCR5380_ICR_SEL) != 0;
}

static bool init_drives(void)
{
	/* the 5380 drives the bus in initiator mode only when TCR.I/O is 0 */
	return ((B.icr & NCR5380_ICR_DBUS) && !(B.tcr & NCR5380_TCR_IO)) || B.arb_bsy;
}

static bool tgt_drives(void)
{
	return B.t_bsy && (B.t_phase & 1) && B.st != TS_SELECTING && B.st != TS_WAIT_SEL_DROP;
}

static uint8_t bus_data(void)
{
	uint8_t v = 0;

	if (init_drives()) {
		v |= B.odr;
	}
	if (tgt_drives()) {
		if (init_drives()) {
			B.stats.conflicts++;
		}
		v |= B.t_data;
	}
	return v;
}

static uint8_t bus_phase(void)
{
	return B.t_bsy ? B.t_phase : 0;
}

static void go_bus_free(void)
{
	B.t_bsy = false;
	B.t_req = false;
	B.req_pending = false;
	B.hs_pending = false;
	B.t_phase = 0;
	B.cur = NULL;
	B.st = TS_FREE;
}

static void schedule_req(enum tstate st, uint8_t phase, uint8_t data, uint32_t delay)
{
	B.st = st;
	B.t_phase = phase;
	B.t_data = data;
	B.t_req = false;
	B.req_pending = true;
	B.delay = delay;
}

static uint32_t din_gap(struct fake_target *t, size_t pos)
{
	for (int i = 0; i < t->ngaps; i++) {
		if (t->gaps[i].pos == pos) {
			return t->gaps[i].ticks;
		}
	}
	return 0;
}

static void enter_status(void)
{
	struct fake_target *t = B.cur;

	if (t->bad_phase) {
		uint8_t p = t->bad_phase;

		t->bad_phase = 0;
		schedule_req(TS_BADPHASE, p, 0, 0);
		return;
	}
	schedule_req(TS_STATUS, SCSI_PHASE_STATUS, t->status, 1);
}

static void enter_data(void)
{
	struct fake_target *t = B.cur;
	uint32_t delay = 2;

	B.data_bytes = 0;
	if (t->hang_in_data) {
		t->hang_in_data = false;
		delay = UINT32_MAX;
	}
	if (t->din_len > 0) {
		B.din_pos = 0;
		delay += din_gap(t, 0);
		schedule_req(TS_DIN, SCSI_PHASE_DATA_IN, t->din[0], delay);
	} else if (t->dout) {
		schedule_req(TS_DOUT, SCSI_PHASE_DATA_OUT, 0, delay);
	} else {
		enter_status();
	}
}

static int cdb_group_len(uint8_t op)
{
	switch (op >> 5) {
	case 0:
		return 6;
	case 1:
	case 2:
		return 10;
	case 5:
		return 12;
	default:
		return 6;
	}
}

/* The target finished one byte handshake. b = byte from the initiator. */
static void byte_done(uint8_t b)
{
	struct fake_target *t = B.cur;

	if (t == NULL) {
		return;
	}

	switch (B.st) {
	case TS_CMD:
		B.cdb[B.cdb_len++] = b;
		if (B.cdb_len == 1) {
			B.cdb_need = cdb_group_len(b);
			if (t->want_long_cdb) {
				t->want_long_cdb = false;
				B.cdb_need += 2;
			}
		}
		if (B.cdb_len < B.cdb_need) {
			schedule_req(TS_CMD, SCSI_PHASE_COMMAND, 0, 0);
			break;
		}
		t->commands++;
		memcpy(t->last_cdb, B.cdb, B.cdb_len);
		t->last_cdb_len = B.cdb_len;
		t->din_len = 0;
		t->ngaps = 0;
		t->dout = false;
		t->status = SCSI_STATUS_GOOD;
		t->ops->command(t, B.cdb, B.cdb_len);
		if (B.cur == NULL) {
			break; /* target went away (e.g. reset) */
		}
		enter_data();
		break;

	case TS_DIN:
		B.din_pos++;
		B.data_bytes++;
		if (t->drop_bsy_after >= 0 && B.data_bytes == (uint32_t)t->drop_bsy_after) {
			t->drop_bsy_after = -1;
			go_bus_free();
			break;
		}
		if (B.din_pos >= t->din_len) {
			enter_status();
		} else {
			schedule_req(TS_DIN, SCSI_PHASE_DATA_IN, t->din[B.din_pos],
				     din_gap(t, B.din_pos));
		}
		break;

	case TS_DOUT:
		B.data_bytes++;
		if (t->drop_bsy_after >= 0 && B.data_bytes == (uint32_t)t->drop_bsy_after) {
			t->drop_bsy_after = -1;
			go_bus_free();
			break;
		}
		if (t->ops->data_out(t, b)) {
			schedule_req(TS_DOUT, SCSI_PHASE_DATA_OUT, 0, 0);
		} else {
			enter_status();
		}
		break;

	case TS_STATUS:
		schedule_req(TS_MSGIN, SCSI_PHASE_MSG_IN, SCSI_MSG_COMMAND_COMPLETE, 1);
		break;

	case TS_MSGIN:
		go_bus_free();
		break;

	case TS_BADPHASE:
		go_bus_free();
		break;

	default:
		break;
	}
}

/* Advance selection / pending REQ. Called on every access. */
static void step(bool tick)
{
	if (B.rst) {
		return;
	}

	switch (B.st) {
	case TS_FREE:
		if (init_sel() && !init_bsy() && !B.t_bsy) {
			uint8_t d = bus_data();

			for (int id = 0; id < 8; id++) {
				struct fake_target *t = B.targets[id];

				if ((d & BIT(id)) && t != NULL && !t->ignore_selection &&
				    (d & ~BIT(id))) {
					B.cur = t;
					B.st = TS_SELECTING;
					B.delay = t->sel_delay;
					t->selections++;
					break;
				}
			}
		}
		break;

	case TS_SELECTING:
		if (!init_sel()) {
			go_bus_free(); /* initiator aborted */
			break;
		}
		if (B.delay > 0) {
			if (tick) {
				B.delay--;
			}
			break;
		}
		B.t_bsy = true;
		B.st = TS_WAIT_SEL_DROP;
		break;

	case TS_WAIT_SEL_DROP:
		if (!init_sel()) {
			B.cdb_len = 0;
			B.cdb_need = 6;
			schedule_req(TS_CMD, SCSI_PHASE_COMMAND, 0, 1);
		}
		break;

	default:
		if (B.req_pending && !B.hs_pending && !(B.icr & NCR5380_ICR_ACK)) {
			if (B.delay > 0) {
				if (tick && B.delay != UINT32_MAX) {
					B.delay--;
				}
			} else {
				B.req_pending = false;
				B.t_req = true;
			}
		}
		break;
	}
}

/* PIO handshake edges. */
static void handshake(void)
{
	bool ack = (B.icr & NCR5380_ICR_ACK) != 0;

	if (B.t_req && ack && !B.hs_pending) {
		if (!(B.t_phase & 1)) {
			if (init_drives()) {
				B.latched = bus_data();
			} else {
				B.stats.undriven++;
				B.latched = 0xff;
			}
		}
		B.t_req = false;
		B.hs_pending = true;
	} else if (B.hs_pending && !ack) {
		B.hs_pending = false;
		byte_done(B.latched);
	}
}

static bool phase_match(void)
{
	return (B.tcr & 7) == bus_phase();
}

static bool drq(void)
{
	if (!B.t_req || !phase_match() || !B.t_bsy) {
		return false;
	}
	if (B.dma_recv && (B.t_phase & 1)) {
		return true;
	}
	if (B.dma_send && !(B.t_phase & 1)) {
		return true;
	}
	return false;
}

/* Emulate the SE glue stalling a DACK access until DRQ (blind mode). */
static bool dack_wait(void)
{
	if (drq()) {
		return true;
	}
	if (B.req_pending && B.delay != UINT32_MAX && phase_match() &&
	    (B.dma_recv || B.dma_send)) {
		B.stats.blind_stalls++;
		B.delay = 0;
		step(false);
		return drq();
	}
	return false;
}

static void do_reset(void)
{
	B.stats.resets++;
	for (int id = 0; id < 8; id++) {
		struct fake_target *t = B.targets[id];

		if (t != NULL) {
			t->resets_seen++;
			if (t->ops->bus_reset) {
				t->ops->bus_reset(t);
			}
		}
	}
	go_bus_free();
	B.stuck_bsy = false;
	B.dma_recv = B.dma_send = false;
	B.arb_bsy = B.aip = B.la = false;
}

static uint8_t reg_read(unsigned int reg)
{
	switch (reg) {
	case NCR5380_CSD:
	case NCR5380_IDR:
		return bus_data();
	case NCR5380_ICR:
		return (B.icr & NCR5380_ICR_WMASK) | (B.aip ? NCR5380_ICR_AIP : 0) |
		       (B.la ? NCR5380_ICR_LA : 0);
	case NCR5380_MR:
		return B.mr;
	case NCR5380_TCR:
		return B.tcr & 0x0f;
	case NCR5380_CSR: {
		uint8_t v = 0;

		if (B.icr & NCR5380_ICR_RST) {
			v |= NCR5380_CSR_RST;
		}
		if (B.t_bsy || init_bsy() || B.stuck_bsy) {
			v |= NCR5380_CSR_BSY;
		}
		if (B.t_req) {
			v |= NCR5380_CSR_REQ;
		}
		v |= bus_phase() << 2;
		if (init_sel()) {
			v |= NCR5380_CSR_SEL;
		}
		return v;
	}
	case NCR5380_BSR: {
		uint8_t v = 0;

		if (phase_match()) {
			v |= NCR5380_BSR_PM;
		}
		if (drq()) {
			v |= NCR5380_BSR_DRQ;
		}
		if (B.icr & NCR5380_ICR_ACK) {
			v |= NCR5380_BSR_ACK;
		}
		if (B.icr & NCR5380_ICR_ATN) {
			v |= NCR5380_BSR_ATN;
		}
		return v;
	}
	case NCR5380_RPI:
	default:
		return 0;
	}
}

static void reg_write(unsigned int reg, uint8_t v)
{
	switch (reg) {
	case NCR5380_ODR:
		B.odr = v;
		break;
	case NCR5380_ICR: {
		bool was_rst = B.icr & NCR5380_ICR_RST;

		B.icr = v & NCR5380_ICR_WMASK;
		if ((v & NCR5380_ICR_RST) && !was_rst) {
			B.rst = true;
			do_reset();
		} else if (!(v & NCR5380_ICR_RST)) {
			B.rst = false;
		}
		break;
	}
	case NCR5380_MR: {
		uint8_t old = B.mr;

		B.mr = v;
		if ((v & NCR5380_MR_ARB) && !(old & NCR5380_MR_ARB)) {
			B.stats.arbitrations++;
			if (B.st == TS_FREE && !B.t_bsy && !init_sel() && !B.stuck_bsy) {
				B.arb_bsy = true;
				B.aip = true;
				if (B.lose_arb > 0) {
					B.lose_arb--;
					B.la = true;
				}
			}
		} else if (!(v & NCR5380_MR_ARB)) {
			B.arb_bsy = false;
			B.aip = false;
			B.la = false;
		}
		if (!(v & NCR5380_MR_DMA)) {
			B.dma_recv = false;
			B.dma_send = false;
		}
		break;
	}
	case NCR5380_TCR:
		B.tcr = v & 0x0f;
		break;
	case NCR5380_SER:
		break;
	case NCR5380_SDS:
		B.dma_send = (B.mr & NCR5380_MR_DMA) != 0;
		break;
	case NCR5380_SDTR:
		break;
	case NCR5380_SDIR:
		B.dma_recv = (B.mr & NCR5380_MR_DMA) != 0;
		break;
	}
}

/* ---------------------------------------------------------------------- */
/* IO hooks                                                                */

static int decode(mem_addr_t addr, mem_addr_t base)
{
	mem_addr_t span = (mem_addr_t)8 << B.shift;

	if (addr < base || addr >= base + span) {
		return -1;
	}
	if ((addr - base) & (((mem_addr_t)1 << B.shift) - 1)) {
		return -1;
	}
	return (int)((addr - base) >> B.shift);
}

uint8_t ncr5380_io_read8(mem_addr_t addr)
{
	unsigned int key = irq_lock();
	uint8_t v = 0xff;
	int reg;

	B.stats.reads++;
	step(true);
	handshake();

	if (addr == B.dack + B.drofs) {
		B.stats.dack_reads++;
		if (B.dma_recv && dack_wait()) {
			v = B.t_data;
			B.t_req = false;
			byte_done(0);
			step(false);
		} else {
			B.stats.dack_errors++;
		}
	} else if ((reg = decode(addr, B.regs)) >= 0) {
		v = reg_read(reg);
	} else {
		B.stats.bad_access++;
	}

	irq_unlock(key);
	return v;
}

void ncr5380_io_write8(uint8_t val, mem_addr_t addr)
{
	unsigned int key = irq_lock();
	int reg;

	B.stats.writes++;
	if (addr == B.dack + B.dwofs) {
		B.stats.dack_writes++;
		if (B.dma_send && dack_wait()) {
			B.t_req = false;
			byte_done(val);
		} else {
			B.stats.dack_errors++;
		}
	} else if (addr >= B.wofs && (reg = decode(addr - B.wofs, B.regs)) >= 0) {
		reg_write(reg, val);
	} else {
		B.stats.bad_access++;
	}
	handshake();
	step(false);
	irq_unlock(key);
}

/* ---------------------------------------------------------------------- */
/* Control                                                                 */

void fake_bus_init(mem_addr_t regs, mem_addr_t dack, uint8_t shift, uint8_t write_offset,
		   uint16_t dack_read_offset, uint16_t dack_write_offset)
{
	memset(&B, 0, sizeof(B));
	B.regs = regs;
	B.dack = dack;
	B.shift = shift;
	B.wofs = write_offset;
	B.drofs = dack_read_offset;
	B.dwofs = dack_write_offset;
	B.st = TS_FREE;
}

void fake_bus_attach(struct fake_target *t, uint8_t id)
{
	t->id = id;
	t->drop_bsy_after = -1;
	B.targets[id] = t;
}

void fake_bus_detach(uint8_t id)
{
	unsigned int key = irq_lock();

	if (B.cur == B.targets[id]) {
		go_bus_free();
	}
	B.targets[id] = NULL;
	irq_unlock(key);
}

struct fake_bus_stats *fake_bus_get_stats(void)
{
	return &B.stats;
}

void fake_bus_clear_stats(void)
{
	unsigned int key = irq_lock();

	memset(&B.stats, 0, sizeof(B.stats));
	irq_unlock(key);
}

void fake_bus_lose_arbitration(int n)
{
	B.lose_arb = n;
}

void fake_bus_stuck_bsy(bool on)
{
	B.stuck_bsy = on;
}

bool fake_bus_idle(void)
{
	return B.st == TS_FREE && !B.t_bsy;
}

void fake_tgt_data_in(struct fake_target *t, const void *buf, size_t len, uint8_t status)
{
	if (len > sizeof(t->din)) {
		len = sizeof(t->din);
	}
	memcpy(t->din, buf, len);
	t->din_len = len;
	t->status = status;
}

void fake_tgt_data_out(struct fake_target *t, uint8_t status)
{
	t->dout = true;
	t->status = status;
}

void fake_tgt_status(struct fake_target *t, uint8_t status)
{
	t->din_len = 0;
	t->dout = false;
	t->status = status;
}

void fake_tgt_gap(struct fake_target *t, size_t pos, uint32_t ticks)
{
	if (t->ngaps < FAKE_MAX_GAPS) {
		t->gaps[t->ngaps].pos = pos;
		t->gaps[t->ngaps].ticks = ticks;
		t->ngaps++;
	}
}
