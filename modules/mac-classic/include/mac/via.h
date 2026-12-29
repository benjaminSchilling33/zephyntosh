/*
 * VIA 6522 access for Apple compact Macintosh computers.
 *
 * Register n is at VBase + (n << 9) on the upper data byte
 * (mac_rom include/hwregs.inc:7-29, include/sysequ.inc:538-553).
 *
 * Interrupt sources are second-level IRQs of the apple,mac-via controller:
 * give the IFR bit (MAC_VIA_IRQ_*) as the interrupt cell in the devicetree
 * and use IRQ_CONNECT(DT_IRQN(node), ...) + irq_enable(DT_IRQN(node)) as
 * usual. The handler must clear its own flag (read T1C-L, touch T2C,
 * read/write SR, or mac_via_ack()).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_VIA_H_
#define MAC_VIA_H_

#include <stdint.h>
#include <zephyr/devicetree.h>
#include <zephyr/irq.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/toolchain.h>

#define MAC_VIA_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(apple_mac_via)
#define MAC_VIA_BASE DT_REG_ADDR(MAC_VIA_NODE)
#define MAC_VIA_SHIFT DT_PROP(MAC_VIA_NODE, reg_shift)
#define MAC_VIA_CLOCK_HZ DT_PROP(MAC_VIA_NODE, clock_frequency)

/* Register numbers (R6522) */
#define MAC_VIA_ORB   0  /* port B data (vBufB) */
#define MAC_VIA_ORAH  1  /* port A with handshake (unused) */
#define MAC_VIA_DDRB  2
#define MAC_VIA_DDRA  3
#define MAC_VIA_T1CL  4
#define MAC_VIA_T1CH  5
#define MAC_VIA_T1LL  6
#define MAC_VIA_T1LH  7
#define MAC_VIA_T2CL  8
#define MAC_VIA_T2CH  9
#define MAC_VIA_SR    10
#define MAC_VIA_ACR   11
#define MAC_VIA_PCR   12
#define MAC_VIA_IFR   13
#define MAC_VIA_IER   14
#define MAC_VIA_ORA   15 /* port A data, no handshake (vBufA) */

/* IFR/IER bits = second-level interrupt lines */
#define MAC_VIA_IRQ_CA2 0 /* one-second clock */
#define MAC_VIA_IRQ_CA1 1 /* vertical blanking (~60.15 Hz) */
#define MAC_VIA_IRQ_SR  2 /* shift register (ADB / keyboard) */
#define MAC_VIA_IRQ_CB2 3
#define MAC_VIA_IRQ_CB1 4
#define MAC_VIA_IRQ_T2  5
#define MAC_VIA_IRQ_T1  6
#define MAC_VIA_NUM_LINES 7

/* Port B bits on SE / Classic (docs/hardware-reference.md "VIA") */
#define MAC_VIA_PB_RTC_DATA  0x01
#define MAC_VIA_PB_RTC_CLK   0x02
#define MAC_VIA_PB_RTC_EN    0x04 /* active low */
#define MAC_VIA_PB_ADB_INT   0x08 /* input, 0 = transceiver interrupt */
#define MAC_VIA_PB_ADB_ST0   0x10
#define MAC_VIA_PB_ADB_ST1   0x20
#define MAC_VIA_PB_SCSI_MASK 0x40 /* 1 = 5380 IRQ masked */
#define MAC_VIA_PB_SND_OFF   0x80 /* 1 = sound disabled */

/* Port A bits on SE / Classic */
#define MAC_VIA_PA_VOL_MASK  0x07
#define MAC_VIA_PA_SNDPG2    0x08 /* 1 = main sound buffer */
#define MAC_VIA_PA_PAGE2     0x40 /* 1 = main screen buffer */
#define MAC_VIA_PA_SCC_WREQ  0x80

/*
 * ALWAYS_INLINE: with -Os GCC otherwise emits out-of-line copies (e.g.
 * mac_via_update.isra.0), and the call, register save and argument passing
 * cost more than the access itself; these run in interrupt handlers (ADB
 * shift register, timer) hundreds of times per second.
 */
static ALWAYS_INLINE uint8_t mac_via_read(unsigned int reg)
{
	return sys_read8(MAC_VIA_BASE + ((mem_addr_t)reg << MAC_VIA_SHIFT));
}

static ALWAYS_INLINE void mac_via_write(unsigned int reg, uint8_t val)
{
	sys_write8(val, MAC_VIA_BASE + ((mem_addr_t)reg << MAC_VIA_SHIFT));
}

/* Atomic read-modify-write: reg = (reg & ~clear) | set. Returns new value. */
static ALWAYS_INLINE uint8_t mac_via_update(unsigned int reg, uint8_t clear, uint8_t set)
{
	unsigned int key = irq_lock();
	uint8_t v = (mac_via_read(reg) & (uint8_t)~clear) | set;

	mac_via_write(reg, v);
	irq_unlock(key);
	return v;
}

/* Clear a pending CA1/CA2/CB1/CB2 (or any) flag by writing it to IFR. */
static ALWAYS_INLINE void mac_via_ack(unsigned int line)
{
	mac_via_write(MAC_VIA_IFR, (uint8_t)(1U << line));
}

#endif /* MAC_VIA_H_ */
