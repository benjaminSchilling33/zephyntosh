/*
 * FAKE <mac/via.h> for tests on native_sim (and other non-Mac targets).
 *
 * Same API as the board's header (mac-classic/include/mac/via.h): register
 * and bit numbers, mac_via_read() / mac_via_write() / mac_via_update() /
 * mac_via_ack(). Register accesses go to the emulated VIA in
 * drivers/adb/adb_via_emul.c instead of the bus. This directory is only on
 * the include path when CONFIG_ADB_VIA_EMUL=y, which requires a
 * "zephyr,adb-via-emul" node, so it never shadows the real header on a Mac
 * board.
 *
 * Interrupts: as on the board, the ADB node's interrupt cell is the IFR bit
 * and the driver uses IRQ_CONNECT(DT_IRQN(node)) + irq_enable(). On
 * native_sim DT_IRQN() is the plain cell (2), a native_sim interrupt line
 * which the emulator raises while (IFR & IER & SR) is set.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_VIA_H_
#define MAC_VIA_H_

#include <stdint.h>
#include <zephyr/devicetree.h>
#include <zephyr/irq.h>

#define MAC_VIA_FAKE 1

#define MAC_VIA_NODE     DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_adb_via_emul)
#define MAC_VIA_CLOCK_HZ 783360

/* Register numbers (R6522) */
#define MAC_VIA_ORB   0
#define MAC_VIA_ORAH  1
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
#define MAC_VIA_ORA   15

/* IFR/IER bits */
#define MAC_VIA_IRQ_CA2 0
#define MAC_VIA_IRQ_CA1 1
#define MAC_VIA_IRQ_SR  2
#define MAC_VIA_IRQ_CB2 3
#define MAC_VIA_IRQ_CB1 4
#define MAC_VIA_IRQ_T2  5
#define MAC_VIA_IRQ_T1  6
#define MAC_VIA_NUM_LINES 7

/* Port B bits on SE / Classic */
#define MAC_VIA_PB_RTC_DATA  0x01
#define MAC_VIA_PB_RTC_CLK   0x02
#define MAC_VIA_PB_RTC_EN    0x04
#define MAC_VIA_PB_ADB_INT   0x08
#define MAC_VIA_PB_ADB_ST0   0x10
#define MAC_VIA_PB_ADB_ST1   0x20
#define MAC_VIA_PB_SCSI_MASK 0x40
#define MAC_VIA_PB_SND_OFF   0x80

/* Port A bits on SE / Classic */
#define MAC_VIA_PA_VOL_MASK  0x07
#define MAC_VIA_PA_SNDPG2    0x08
#define MAC_VIA_PA_PAGE2     0x40
#define MAC_VIA_PA_SCC_WREQ  0x80

/* Provided by the emulated VIA (adb_via_emul.c) */
uint8_t adb_via_emul_reg_read(unsigned int reg);
void adb_via_emul_reg_write(unsigned int reg, uint8_t val);

static inline uint8_t mac_via_read(unsigned int reg)
{
	return adb_via_emul_reg_read(reg);
}

static inline void mac_via_write(unsigned int reg, uint8_t val)
{
	adb_via_emul_reg_write(reg, val);
}

static inline uint8_t mac_via_update(unsigned int reg, uint8_t clear, uint8_t set)
{
	unsigned int key = irq_lock();
	uint8_t v = (mac_via_read(reg) & (uint8_t)~clear) | set;

	mac_via_write(reg, v);
	irq_unlock(key);
	return v;
}

static inline void mac_via_ack(unsigned int line)
{
	mac_via_write(MAC_VIA_IFR, (uint8_t)(1U << line));
}

#endif /* MAC_VIA_H_ */
