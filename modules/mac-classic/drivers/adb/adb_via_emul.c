/*
 * Copyright (c) 2026 The mac-zephyr contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Emulated VIA (only what ADB uses) + ADB transceiver + ADB keyboard and
 * mouse, for unit tests of the "apple,mac-adb" host driver.
 *
 * The transceiver protocol follows the transceiver model of the Snow
 * emulator (github.com/twvd/snow, core/src/mac/adb/transceiver.rs, MIT),
 * which is what the emulator used for development runs, re-implemented
 * here in C from its documented behaviour:
 *  - it acts on changes of the state lines ST1:ST0 (VIA PB5:PB4),
 *  - every byte through the VIA shift register takes ~90 us and raises
 *    the VIA SR interrupt,
 *  - PB3 (/INT, low = asserted) flags: timeout with Talk byte 0 (state 1),
 *    SRQ with byte 1 (state 2), end of data on later bytes, "Report
 *    pending" with an autopoll command byte, "refused" with a command,
 *  - a Talk runs when the CPU moves to state 1 after the command; going
 *    to idle instead just (re)arms the autopoll on that Talk,
 *  - Listen data is collected and run on the bus when the CPU goes idle,
 *  - SendReset/Flush run as soon as the command byte is in,
 *  - in idle the last Talk is autopolled (every ~11 ms incl. bus time) and
 *    a Report is sent when the device answers or another device asked
 *    for service,
 *  - a byte is re-sent after 500 ms without state change (keepalive).
 * Bus timings (command ~1.9 ms, reply timeout 260 us, 800 us/byte, reset
 * 3 ms) are those of the Snow model / IM V ch. 20.
 *
 * VIA side: R6522 semantics for SR (read/write clears IFR bit 2, shift in
 * only in mode 011, shift out in mode 111), IFR (write 1 to clear, bit 7
 * summary), IER (bit 7 set/clear), port B with DDRB (PB3 = /INT input).
 * The registers are reached through the fake <mac/via.h>
 * (emul/include/mac/via.h), so the host driver uses exactly the same calls
 * as with the board's header. The SR interrupt is level-style: while
 * IFR & IER bit 2 is set, the devicetree interrupt line of the
 * "apple,mac-adb" child node is raised once (native_sim:
 * posix_sw_set_pending_IRQ(), i.e. the real IRQ_CONNECT'ed ISR runs in
 * interrupt context like on the Mac).
 */

#define DT_DRV_COMPAT zephyr_adb_via_emul

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adb/adb_via_emul.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <string.h>

#include <mac/via.h> /* the fake one, emul/include/mac/via.h */

#ifndef MAC_VIA_FAKE
#error "adb_via_emul needs the fake <mac/via.h> (emul/include)"
#endif

#ifdef CONFIG_ARCH_POSIX
#include "irq_handler.h" /* posix_sw_set_pending_IRQ() */
#else
#include <zephyr/sw_isr_table.h>
#endif

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "exactly one emulated VIA");

/* The ADB host node whose interrupt we raise (child of the emulated VIA) */
#define ADB_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(apple_mac_adb)
#if DT_NODE_EXISTS(ADB_NODE)
#define ADB_IRQN DT_IRQN(ADB_NODE)
#endif

LOG_MODULE_REGISTER(adb_via_emul, CONFIG_ADB_LOG_LEVEL);

#define TICK_US CONFIG_ADB_VIA_EMUL_TICK_US
#define US(x)   ((uint32_t)DIV_ROUND_UP((x), TICK_US))

#define SHIFT_TIME     US(90)
#define COMMAND_TIME   US(1900)
#define REPLY_TIMEOUT  US(260)
#define DATA_BYTE_TIME US(800)
#define RESET_TIME     US(3000)
#define AUTOPOLL_TIME  US(4000)
#define KEEPALIVE_TIME US(500000)

#define ST_SHIFT 4 /* PB4/PB5 = ST0/ST1 */
#define INT_BIT  3 /* PB3 = /INT */
BUILD_ASSERT(MAC_VIA_PB_ADB_ST0 == BIT(ST_SHIFT) && MAC_VIA_PB_ADB_INT == BIT(INT_BIT));

enum lines {
	L_CMD = 0,  /* ST1:ST0 = 00 */
	L_D1 = 1,   /* 01 (even) */
	L_D2 = 2,   /* 10 (odd) */
	L_IDLE = 3, /* 11 */
	L_NONE = -1,
};

enum pstate {
	P_READY,
	P_CMD_IN,
	P_TALK_RX,
	P_LISTEN_RX,
	P_LISTEN_DATA_IN,
	P_ON_BUS,
	P_REPORT,
	P_REPORT_SENT,
};

#define KBD_QUEUE 64

struct emul_kbd {
	uint8_t q[KBD_QUEUE];
	uint8_t head, tail;
	int reg2;
};

struct emul_mouse {
	int dx, dy;
	bool button;     /* true = pressed */
	bool button_rep; /* last reported */
	bool dirty;
};

struct emul_adb_dev {
	bool present;
	bool is_kbd;
	uint8_t def_addr, addr;
	uint8_t def_handler, handler;
};

struct emul_xcvr {
	enum lines state_lines;
	enum lines last_lines;
	enum pstate p;
	uint32_t bus_time;
	uint8_t command;
	bool has_autopoll;
	uint8_t autopoll;
	bool cur_is_autopoll;
	uint8_t buf[8];
	uint8_t len;
	uint8_t pos;
	bool timeout;
	bool srq;
	bool intr;
	uint8_t last;
	uint32_t autopoll_time;
	uint32_t keepalive_time;
	/* shifter */
	bool sh_to_via;
	uint8_t sh_byte;
	uint32_t sh_time;
	uint8_t sh_in;
};

struct emul_data {
	struct k_spinlock lock;
	/* VIA registers */
	uint8_t regs[16];
	uint8_t ifr, ier;
	bool irq_raised; /* SR line raised to the CPU, not yet cleared */
	/* transceiver + devices */
	struct emul_xcvr x;
	struct emul_adb_dev devs[2]; /* 0 = keyboard, 1 = mouse */
	struct emul_kbd kbd;
	struct emul_mouse mouse;
	bool stuck;
	struct adb_via_emul_stats stats;
	struct k_timer timer;
	int64_t last_us;
	const struct device *dev;
};

struct emul_config {
	bool no_keyboard;
	bool no_mouse;
	uint8_t kbd_handler;
};

/* ------------------------------------------------------------- devices -- */

static bool dev_srq(struct emul_data *d, int i)
{
	if (!d->devs[i].present) {
		return false;
	}
	if (d->devs[i].is_kbd) {
		return d->kbd.head != d->kbd.tail;
	}
	return d->mouse.dirty;
}

static void dev_flush(struct emul_data *d, int i)
{
	if (d->devs[i].is_kbd) {
		d->kbd.head = d->kbd.tail = 0;
	} else {
		d->mouse.dx = d->mouse.dy = 0;
		d->mouse.dirty = false;
	}
}

static void dev_reset(struct emul_data *d, int i)
{
	d->devs[i].addr = d->devs[i].def_addr;
	d->devs[i].handler = d->devs[i].def_handler;
	dev_flush(d, i);
}

static int clamp7(int *acc)
{
	int v = CLAMP(*acc, -64, 63);

	*acc -= v;
	return v;
}

static uint8_t dev_talk(struct emul_data *d, int i, uint8_t reg, uint8_t *out)
{
	struct emul_adb_dev *ad = &d->devs[i];
	uint8_t n = 0;

	switch (reg) {
	case 0:
		if (ad->is_kbd) {
			struct emul_kbd *k = &d->kbd;

			for (int j = 0; j < 2 && k->head != k->tail; j++) {
				uint8_t ev = k->q[k->tail];

				if ((ev & 0x7F) == 0x7F) {
					/* Power key: alone, in both bytes ($7F7F / $FFFF) */
					if (n == 0) {
						k->tail = (uint8_t)((k->tail + 1) % KBD_QUEUE);
						out[0] = out[1] = (ev & 0x80) ? 0xFF : 0x7F;
						n = 2;
					}
					break;
				}
				k->tail = (uint8_t)((k->tail + 1) % KBD_QUEUE);
				out[n++] = ev;
			}
			if (n == 2 && out[0] != out[1]) {
				d->stats.kbd_two_key_replies++;
			}
			if (n == 1) {
				out[n++] = 0xFF; /* 0 or 2 bytes */
			}
			if (n != 0) {
				d->stats.kbd_replies++;
			}
		} else if (d->mouse.dirty) {
			struct emul_mouse *m = &d->mouse;
			int dy = clamp7(&m->dy);
			int dx = clamp7(&m->dx);

			out[0] = (uint8_t)((m->button ? 0x00 : 0x80) | ((uint8_t)dy & 0x7F));
			out[1] = (uint8_t)(0x80 | ((uint8_t)dx & 0x7F));
			m->button_rep = m->button;
			m->dirty = (m->dx != 0) || (m->dy != 0);
			n = 2;
			d->stats.mouse_replies++;
		}
		break;
	case 2:
		if (ad->is_kbd) {
			out[0] = 0xFF;
			out[1] = 0xFF;
			n = 2;
		}
		break;
	case 3:
		/* exceptional event + SRQ enable + address, handler ID */
		out[0] = (uint8_t)(0x60 | (ad->addr & 0x0F));
		out[1] = ad->handler;
		n = 2;
		break;
	default:
		break;
	}
	return n;
}

static void dev_listen(struct emul_data *d, int i, uint8_t reg, const uint8_t *buf, uint8_t len)
{
	struct emul_adb_dev *ad = &d->devs[i];

	if (reg == 3) {
		/* IM V / Snow AdbReg3::apply_listen */
		switch (buf[1]) {
		case 0xFF:
			break;
		case 0xFE:
		case 0x00:
			ad->addr = buf[0] & 0x0F;
			break;
		default:
			ad->addr = buf[0] & 0x0F;
			ad->handler = buf[1];
			break;
		}
	} else if (reg == 2 && ad->is_kbd) {
		d->kbd.reg2 = (buf[0] << 8) | buf[1];
	}
	ARG_UNUSED(len);
}

static int find_dev(struct emul_data *d, uint8_t addr)
{
	for (int i = 0; i < 2; i++) {
		if (d->devs[i].present && d->devs[i].addr == addr) {
			return i;
		}
	}
	return -1;
}

/* ----------------------------------------------------------------- VIA -- */

static uint8_t sr_mode(struct emul_data *d)
{
	return (d->regs[MAC_VIA_ACR] >> 2) & 7U;
}

/* the transceiver clocks 8 bits through the VIA SR */
static uint8_t via_shift(struct emul_data *d, bool to_via, uint8_t byte)
{
	uint8_t mode = sr_mode(d);
	uint8_t out = 0xFF;

	if (mode == 7U) {
		out = d->regs[MAC_VIA_SR];
		if (to_via) {
			d->stats.dir_conflicts++;
		}
	} else if (mode == 3U) {
		d->regs[MAC_VIA_SR] = to_via ? byte : 0xFF;
	} else {
		d->stats.lost_shifts++;
		return 0xFF;
	}
	d->ifr |= BIT(MAC_VIA_IRQ_SR);
	return out;
}

static uint8_t portb_in(struct emul_data *d)
{
	/* inputs: PB3 = /INT, everything else pulled up */
	uint8_t in = (uint8_t)~BIT(INT_BIT);

	if (!d->x.intr) {
		in |= BIT(INT_BIT);
	}
	return (uint8_t)((d->regs[MAC_VIA_ORB] & d->regs[MAC_VIA_DDRB]) |
			 (in & ~d->regs[MAC_VIA_DDRB]));
}

static uint8_t reg_read_locked(struct emul_data *d, uint8_t reg)
{
	switch (reg & 0x0F) {
	case MAC_VIA_ORB:
		return portb_in(d);
	case MAC_VIA_SR:
		d->ifr &= (uint8_t)~BIT(MAC_VIA_IRQ_SR);
		return d->regs[MAC_VIA_SR];
	case MAC_VIA_IFR:
		return (uint8_t)(d->ifr | ((d->ifr & d->ier & 0x7F) ? 0x80 : 0));
	case MAC_VIA_IER:
		return (uint8_t)(d->ier | 0x80);
	default:
		return d->regs[reg & 0x0F];
	}
}

static void reg_write_locked(struct emul_data *d, uint8_t reg, uint8_t val)
{
	switch (reg & 0x0F) {
	case MAC_VIA_SR:
		d->ifr &= (uint8_t)~BIT(MAC_VIA_IRQ_SR);
		d->regs[MAC_VIA_SR] = val;
		break;
	case MAC_VIA_IFR:
		d->ifr &= (uint8_t)~(val & 0x7F);
		break;
	case MAC_VIA_IER:
		if (val & 0x80) {
			d->ier |= val & 0x7F;
		} else {
			d->ier &= (uint8_t)~(val & 0x7F);
		}
		break;
	default:
		d->regs[reg & 0x0F] = val;
		break;
	}
}

static struct emul_data *the_emul;

/* fake <mac/via.h> backend */
uint8_t adb_via_emul_reg_read(unsigned int reg)
{
	struct emul_data *d = the_emul;
	k_spinlock_key_t key;
	uint8_t v;

	__ASSERT(d != NULL, "VIA access before the emulated VIA is initialised");
	key = k_spin_lock(&d->lock);
	v = reg_read_locked(d, (uint8_t)reg);
	if ((d->ifr & d->ier & BIT(MAC_VIA_IRQ_SR)) == 0U) {
		d->irq_raised = false;
	}
	k_spin_unlock(&d->lock, key);
	return v;
}

void adb_via_emul_reg_write(unsigned int reg, uint8_t val)
{
	struct emul_data *d = the_emul;
	k_spinlock_key_t key;

	__ASSERT(d != NULL, "VIA access before the emulated VIA is initialised");
	key = k_spin_lock(&d->lock);
	reg_write_locked(d, (uint8_t)reg, val);
	if ((d->ifr & d->ier & BIT(MAC_VIA_IRQ_SR)) == 0U) {
		d->irq_raised = false;
	}
	k_spin_unlock(&d->lock, key);
}

/* --------------------------------------------------------- transceiver -- */

static void sh_start(struct emul_xcvr *x, bool to_via, uint8_t byte)
{
	x->sh_to_via = to_via;
	x->sh_byte = byte;
	x->sh_time = SHIFT_TIME;
}

static enum lines new_lines(struct emul_xcvr *x)
{
	if (x->state_lines == x->last_lines) {
		return L_NONE;
	}
	x->last_lines = x->state_lines;
	x->intr = false;
	x->keepalive_time = 0;
	return x->state_lines;
}

static void x_send(struct emul_xcvr *x, uint8_t b)
{
	x->last = b;
	sh_start(x, true, b);
}

static void send_data(struct emul_xcvr *x)
{
	uint8_t b;

	if (x->pos >= x->len) {
		x->intr = true;
	}
	b = (x->pos < x->len) ? x->buf[x->pos] : 0xFF;
	if (x->pos < 255) {
		x->pos++;
	}
	x_send(x, b);
}

static void send_first(struct emul_xcvr *x)
{
	x->intr = x->timeout;
	x->timeout = false;
	send_data(x);
}

static void send_second(struct emul_xcvr *x)
{
	x->intr = x->srq;
	x->srq = false;
	send_data(x);
}

static void take_command(struct emul_xcvr *x)
{
	x->p = P_CMD_IN;
	sh_start(x, false, 0);
}

static void keepalive(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;

	if (++x->keepalive_time >= KEEPALIVE_TIME) {
		x->keepalive_time = 0;
		x->intr = false;
		d->stats.keepalives++;
		x_send(x, x->last);
	}
}

static void start_command(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;
	uint8_t addr = x->command >> 4;
	uint8_t reg = x->command & 3;
	uint32_t t;

	switch ((x->command >> 2) & 3) {
	case 3: { /* Talk */
		int i = find_dev(d, addr);

		x->len = (i >= 0) ? dev_talk(d, i, reg, x->buf) : 0;
		x->pos = 0;
		t = COMMAND_TIME + (x->len ? x->len * DATA_BYTE_TIME : REPLY_TIMEOUT);
		d->stats.talks++;
		break;
	}
	case 0:
		if ((x->command & 3) == 0) {
			t = RESET_TIME;
			break;
		}
		__fallthrough;
	default:
		t = COMMAND_TIME + x->len * DATA_BYTE_TIME;
		break;
	}
	x->bus_time = MAX(t, 1U);
	x->p = P_ON_BUS;
}

static void log_cmd(struct emul_data *d, uint8_t cmd)
{
	d->stats.log[d->stats.log_count % ADB_VIA_EMUL_LOG_SIZE] = cmd;
	d->stats.log_count++;
}

static void new_command(struct emul_data *d, uint8_t b)
{
	struct emul_xcvr *x = &d->x;

	x->last = 0xFF;
	x->command = b;
	x->len = 0;
	x->pos = 0;
	x->cur_is_autopoll = false;
	d->stats.commands++;
	log_cmd(d, b);
	switch ((b >> 2) & 3) {
	case 3:
		x->p = P_TALK_RX;
		break;
	case 2:
		x->p = P_LISTEN_RX;
		break;
	default:
		start_command(d);
		break;
	}
}

static void command_done(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;
	uint8_t addr = x->command >> 4;
	uint8_t reg = x->command & 3;
	int i = find_dev(d, addr);

	x->p = P_READY;
	x->srq = false;
	for (int j = 0; j < 2; j++) {
		if (d->devs[j].present && d->devs[j].addr != addr && dev_srq(d, j)) {
			x->srq = true;
		}
	}

	switch ((x->command >> 2) & 3) {
	case 0:
		if ((x->command & 3) == 0) { /* SendReset */
			for (int j = 0; j < 2; j++) {
				dev_reset(d, j);
			}
			d->stats.resets++;
			memset(x, 0, sizeof(*x));
			x->state_lines = L_IDLE;
			x->last_lines = L_IDLE;
			x->p = P_READY;
			break;
		}
		if ((x->command & 3) == 1) { /* Flush */
			if (i >= 0) {
				dev_flush(d, i);
			}
			d->stats.flushes++;
			x->timeout = true;
			if (x->srq) {
				x->p = P_REPORT;
				x->intr = true;
			}
		}
		break;
	case 2: /* Listen */
		if (x->len < 2) {
			d->stats.protocol_errors++;
		} else if (i >= 0) {
			dev_listen(d, i, reg, x->buf, x->len);
		}
		if (x->len >= 2) {
			d->stats.listens++;
		}
		x->srq = false;
		x->timeout = false;
		if (x->last_lines == L_CMD) {
			take_command(x);
		}
		break;
	case 3: /* Talk */
		x->timeout = x->len < 2;
		if (x->timeout) {
			x->len = 2;
			x->buf[0] = 0xFF;
			x->buf[1] = 0xFF;
		}
		x->pos = 0;
		if (x->last_lines == L_D1) {
			send_first(x);
		} else if (!x->timeout || x->srq) {
			x->p = P_REPORT;
			x->intr = true;
		}
		break;
	default:
		break;
	}
}

static void autopoll(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;

	keepalive(d);
	if (x->sh_time != 0 || x->last_lines != L_IDLE || !x->has_autopoll) {
		return;
	}
	if (++x->autopoll_time >= AUTOPOLL_TIME) {
		x->autopoll_time = 0;
		x->command = x->autopoll;
		x->cur_is_autopoll = true;
		d->stats.autopolls++;
		start_command(d);
	}
}

static void send_report(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;

	x->p = P_REPORT_SENT;
	d->stats.reports++;
	x_send(x, x->has_autopoll ? x->autopoll : 0);
}

static void read_report(struct emul_xcvr *x)
{
	x->p = P_READY;
	send_first(x);
}

static void refuse_command(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;

	d->stats.refused++;
	x->intr = true;
	x->last = 0xFF;
	x->p = P_REPORT_SENT;
	sh_start(x, false, 0);
}

static void step(struct emul_data *d)
{
	struct emul_xcvr *x = &d->x;
	enum lines l;

	switch (x->p) {
	case P_ON_BUS:
		if (x->bus_time > 1) {
			x->bus_time--;
		} else {
			command_done(d);
		}
		break;
	case P_CMD_IN:
		new_command(d, x->sh_in);
		break;
	case P_LISTEN_DATA_IN:
		x->last = x->sh_in;
		if (x->len < sizeof(x->buf)) {
			x->buf[x->len++] = x->sh_in;
		}
		x->p = P_LISTEN_RX;
		break;
	case P_READY:
		l = new_lines(x);
		if (l == L_CMD) {
			take_command(x);
		} else if (l == L_D1) {
			send_first(x);
		} else if (l == L_D2) {
			send_second(x);
		} else if (l == L_NONE) {
			autopoll(d);
		}
		break;
	case P_TALK_RX:
		l = new_lines(x);
		if (l == L_CMD) {
			take_command(x);
		} else if (l == L_D1) {
			x->has_autopoll = true;
			x->autopoll = x->command;
			x->autopoll_time = 0;
			start_command(d);
		} else if (l == L_IDLE) {
			x->has_autopoll = true;
			x->autopoll = x->command;
			x->autopoll_time = 0;
			x->p = P_READY;
		} else if (l == L_D2) {
			d->stats.protocol_errors++;
			send_second(x);
		} else {
			keepalive(d);
		}
		break;
	case P_LISTEN_RX:
		l = new_lines(x);
		if (l == L_D1 || l == L_D2) {
			x->p = P_LISTEN_DATA_IN;
			sh_start(x, false, 0);
		} else if (l == L_CMD || l == L_IDLE) {
			start_command(d);
		} else {
			keepalive(d);
		}
		break;
	case P_REPORT:
		l = new_lines(x);
		if (l == L_CMD) {
			refuse_command(d);
		} else if (l == L_D1) {
			read_report(x);
		} else if (l == L_D2) {
			send_second(x);
		} else if (l == L_IDLE || x->last_lines == L_IDLE) {
			send_report(d);
		} else {
			keepalive(d);
		}
		break;
	case P_REPORT_SENT:
		l = new_lines(x);
		if (l == L_CMD) {
			refuse_command(d);
		} else if (l == L_D1) {
			read_report(x);
		} else if (l == L_D2) {
			send_second(x);
		} else if (l == L_NONE) {
			keepalive(d);
		}
		break;
	}
}

/*
 * Raise the SR interrupt to the CPU if it is pending and enabled (level
 * semantics: once per assertion; re-armed when the flag or enable drops).
 * Returns true if an interrupt was raised.
 */
static bool dispatch_irqs(const struct device *dev)
{
	struct emul_data *d = dev->data;
	k_spinlock_key_t key = k_spin_lock(&d->lock);
	bool raise = (d->ifr & d->ier & BIT(MAC_VIA_IRQ_SR)) != 0U && !d->irq_raised;

	if (raise) {
		d->irq_raised = true;
	}
	k_spin_unlock(&d->lock, key);
	if (!raise) {
		return false;
	}
#if defined(ADB_IRQN) && defined(CONFIG_ARCH_POSIX)
	/* native_sim interrupt line = devicetree cell; runs the real ISR */
	posix_sw_set_pending_IRQ(ADB_IRQN);
#elif defined(ADB_IRQN)
	{
		/* other test targets: call the connected ISR (we are in a timer ISR) */
		const struct _isr_table_entry *e =
			&_sw_isr_table[ADB_IRQN - CONFIG_GEN_IRQ_START_VECTOR];

		if (irq_is_enabled(ADB_IRQN)) {
			e->isr(e->arg);
		}
	}
#endif
	return true;
}

/* One transceiver tick. Returns true if it raised the SR interrupt. */
static bool emul_tick(const struct device *dev)
{
	struct emul_data *d = dev->data;
	struct emul_xcvr *x = &d->x;
	k_spinlock_key_t key = k_spin_lock(&d->lock);
	uint8_t pb;

	if (d->stuck) {
		k_spin_unlock(&d->lock, key);
		return false;
	}
	pb = (uint8_t)(d->regs[MAC_VIA_ORB] | ~d->regs[MAC_VIA_DDRB]);
	x->state_lines = (enum lines)((pb >> ST_SHIFT) & 3);

	if (x->sh_time != 0U && --x->sh_time == 0U) {
		uint8_t r = via_shift(d, x->sh_to_via, x->sh_byte);

		if (!x->sh_to_via) {
			x->sh_in = r;
		}
		k_spin_unlock(&d->lock, key);
		/*
		 * The CPU takes the SR interrupt long before the transceiver's
		 * next step (it is far faster than the PIC): let the ISR run
		 * before ticking on.
		 */
		if (dispatch_irqs(dev)) {
			return true;
		}
		key = k_spin_lock(&d->lock);
	}
	if (x->sh_time == 0U) {
		step(d);
	}
	k_spin_unlock(&d->lock, key);
	return dispatch_irqs(dev);
}

static void emul_timer(struct k_timer *t)
{
	struct emul_data *d = CONTAINER_OF(t, struct emul_data, timer);
	int64_t now = (int64_t)k_ticks_to_us_floor64(k_uptime_ticks());
	int64_t n = (now - d->last_us) / TICK_US;

	if (n <= 0) {
		return;
	}
	if (n > 100000) {
		/* way behind (debugger, host load): drop the backlog */
		d->last_us += (n - 100000) * TICK_US;
		n = 100000;
	}
	while (n-- > 0) {
		d->last_us += TICK_US;
		if (emul_tick(d->dev) && IS_ENABLED(CONFIG_ARCH_POSIX)) {
			/*
			 * native_sim takes the raised interrupt after this
			 * callback: tick the rest of the backlog afterwards.
			 * (Elsewhere the ISR has already run synchronously.)
			 */
			break;
		}
	}
}

/* ------------------------------------------------------- test controls -- */

int adb_via_emul_key(const struct device *emul, uint8_t code, bool pressed)
{
	struct emul_data *d = emul->data;
	k_spinlock_key_t key = k_spin_lock(&d->lock);
	uint8_t next = (uint8_t)((d->kbd.head + 1) % KBD_QUEUE);
	int ret = 0;

	if (next == d->kbd.tail) {
		ret = -ENOMEM;
	} else {
		d->kbd.q[d->kbd.head] = (uint8_t)((code & 0x7F) | (pressed ? 0 : 0x80));
		d->kbd.head = next;
	}
	k_spin_unlock(&d->lock, key);
	return ret;
}

int adb_via_emul_mouse(const struct device *emul, int dx, int dy, bool button)
{
	struct emul_data *d = emul->data;
	k_spinlock_key_t key = k_spin_lock(&d->lock);

	d->mouse.dx += dx;
	d->mouse.dy += dy;
	d->mouse.button = button;
	d->mouse.dirty = d->mouse.dirty || dx != 0 || dy != 0 ||
			 (button != d->mouse.button_rep);
	k_spin_unlock(&d->lock, key);
	return 0;
}

static int dev_index(uint8_t def_addr)
{
	return def_addr == 2 ? 0 : (def_addr == 3 ? 1 : -1);
}

int adb_via_emul_set_present(const struct device *emul, uint8_t def_addr, bool present)
{
	struct emul_data *d = emul->data;
	int i = dev_index(def_addr);
	k_spinlock_key_t key;

	if (i < 0) {
		return -EINVAL;
	}
	key = k_spin_lock(&d->lock);
	d->devs[i].present = present;
	k_spin_unlock(&d->lock, key);
	return 0;
}

void adb_via_emul_set_stuck(const struct device *emul, bool stuck)
{
	struct emul_data *d = emul->data;

	d->stuck = stuck;
}

int adb_via_emul_get_addr(const struct device *emul, uint8_t def_addr)
{
	struct emul_data *d = emul->data;
	int i = dev_index(def_addr);

	return i < 0 ? -EINVAL : d->devs[i].addr;
}

int adb_via_emul_kbd_pending(const struct device *emul)
{
	struct emul_data *d = emul->data;

	return (d->kbd.head - d->kbd.tail + KBD_QUEUE) % KBD_QUEUE;
}

int adb_via_emul_kbd_reg2(const struct device *emul)
{
	struct emul_data *d = emul->data;

	return d->kbd.reg2;
}

void adb_via_emul_get_stats(const struct device *emul, struct adb_via_emul_stats *stats)
{
	struct emul_data *d = emul->data;
	k_spinlock_key_t key = k_spin_lock(&d->lock);

	*stats = d->stats;
	k_spin_unlock(&d->lock, key);
}

void adb_via_emul_reset_stats(const struct device *emul)
{
	struct emul_data *d = emul->data;
	k_spinlock_key_t key = k_spin_lock(&d->lock);

	memset(&d->stats, 0, sizeof(d->stats));
	k_spin_unlock(&d->lock, key);
}

static int emul_init(const struct device *dev)
{
	const struct emul_config *cfg = dev->config;
	struct emul_data *d = dev->data;

	d->dev = dev;
	the_emul = d;
	/* power-on: VIA registers 0, transceiver idle */
	d->x.state_lines = L_IDLE;
	d->x.last_lines = L_IDLE;
	d->x.p = P_READY;
	d->kbd.reg2 = -1;
	d->devs[0] = (struct emul_adb_dev){ .present = !cfg->no_keyboard, .is_kbd = true,
					    .def_addr = 2, .addr = 2,
					    .def_handler = cfg->kbd_handler,
					    .handler = cfg->kbd_handler };
	d->devs[1] = (struct emul_adb_dev){ .present = !cfg->no_mouse, .is_kbd = false,
					    .def_addr = 3, .addr = 3, .def_handler = 1,
					    .handler = 1 };
	k_timer_init(&d->timer, emul_timer, NULL);
	d->last_us = (int64_t)k_ticks_to_us_floor64(k_uptime_ticks());
	k_timer_start(&d->timer, K_USEC(TICK_US), K_USEC(TICK_US));
	return 0;
}

#define EMUL_INIT(n)                                                                           \
	static const struct emul_config emul_config_##n = {                                    \
		.no_keyboard = DT_INST_PROP(n, no_keyboard),                                   \
		.no_mouse = DT_INST_PROP(n, no_mouse),                                         \
		.kbd_handler = DT_INST_PROP(n, keyboard_handler_id),                           \
	};                                                                                     \
	static struct emul_data emul_data_##n;                                                 \
	DEVICE_DT_INST_DEFINE(n, emul_init, NULL, &emul_data_##n, &emul_config_##n,            \
			      POST_KERNEL, 0, NULL);

DT_INST_FOREACH_STATUS_OKAY(EMUL_INIT)
