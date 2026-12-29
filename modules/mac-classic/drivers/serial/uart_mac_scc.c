/*
 * Polled UART driver for the Zilog 8530 SCC of the compact Macintosh.
 *
 * Reads happen at the read base (0x9FFFF8), writes at the write base
 * (0xBFFFF9); channel A control/data at +2/+6, channel B at +0/+4
 * (mac_rom include/hwregs.inc:66-77). The SCC needs recovery time between
 * accesses; the ROM inserts MOVE.L (SP),(SP) stalls (boot_install.s:650-660),
 * we use a short delay loop.
 *
 * Baud rate generator clocked from PCLK = 3.672 MHz:
 *   TC = PCLK / (2 * 16 * baud) - 2   (9600 -> 10, 57600 -> 0)
 *
 * Interrupt-driven operation (level 2) is future work (docs/design.md
 * "Serial port").
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT apple_mac_scc_channel

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/sys_io.h>

#define SCC_NODE  DT_COMPAT_GET_ANY_STATUS_OKAY(apple_mac_scc)
#define SCC_RD    DT_REG_ADDR_BY_NAME(SCC_NODE, read)
#define SCC_WR    DT_REG_ADDR_BY_NAME(SCC_NODE, write)
#define SCC_PCLK  DT_PROP(SCC_NODE, clock_frequency)

struct scc_config {
	mem_addr_t rd_ctl, rd_data, wr_ctl, wr_data;
	uint8_t chan;     /* 0 = A, 1 = B */
	uint32_t baud;
};

static inline void scc_delay(void)
{
	/* ~2 us at 7.8 MHz; SCC needs ~4 PCLK between accesses. */
	for (volatile int i = 0; i < 2; i++) {
	}
}

static uint8_t scc_rr(const struct scc_config *c, uint8_t reg)
{
	if (reg != 0) {
		sys_write8(reg, c->wr_ctl);
		scc_delay();
	}
	uint8_t v = sys_read8(c->rd_ctl);

	scc_delay();
	return v;
}

static void scc_wr(const struct scc_config *c, uint8_t reg, uint8_t val)
{
	if (reg != 0) {
		sys_write8(reg, c->wr_ctl);
		scc_delay();
	}
	sys_write8(val, c->wr_ctl);
	scc_delay();
}

static int scc_poll_in(const struct device *dev, unsigned char *ch)
{
	const struct scc_config *c = dev->config;
	unsigned int key = irq_lock();
	int ret = -1;

	if (scc_rr(c, 0) & 0x01) {
		*ch = sys_read8(c->rd_data);
		scc_delay();
		ret = 0;
	}
	irq_unlock(key);
	return ret;
}

static void scc_poll_out(const struct device *dev, unsigned char ch)
{
	const struct scc_config *c = dev->config;

	/* Bounded wait so a dead/absent SCC can never hang printk. */
	for (int i = 0; i < 20000; i++) {
		unsigned int key = irq_lock();

		if (scc_rr(c, 0) & 0x04) {
			sys_write8(ch, c->wr_data);
			scc_delay();
			irq_unlock(key);
			return;
		}
		irq_unlock(key);
	}
}

static int scc_init(const struct device *dev)
{
	const struct scc_config *c = dev->config;
	uint32_t tc = SCC_PCLK / (32U * c->baud);
	unsigned int key = irq_lock();

	tc = tc >= 2 ? tc - 2 : 0;

	(void)sys_read8(c->rd_ctl);          /* resync register pointer */
	scc_delay();
	scc_wr(c, 9, c->chan == 0 ? 0x80 : 0x40); /* channel reset */
	for (volatile int i = 0; i < 20; i++) {
	}
	scc_wr(c, 4, 0x44);   /* x16 clock, 1 stop bit, no parity */
	scc_wr(c, 3, 0xC0);   /* Rx 8 bits, disabled */
	scc_wr(c, 5, 0x62);   /* Tx 8 bits, RTS, disabled */
	scc_wr(c, 10, 0x00);  /* NRZ */
	scc_wr(c, 11, 0x50);  /* Rx/Tx clock = BRG */
	scc_wr(c, 14, 0x00);  /* BRG source = RTxC/PCLK, BRG off */
	scc_wr(c, 12, tc & 0xFF);
	scc_wr(c, 13, (tc >> 8) & 0xFF);
	scc_wr(c, 14, 0x01);  /* BRG on */
	scc_wr(c, 3, 0xC1);   /* Rx on */
	scc_wr(c, 5, 0x6A);   /* Tx on */
	scc_wr(c, 1, 0x00);   /* no interrupts */
	scc_wr(c, 15, 0x00);
	scc_wr(c, 0, 0x10);   /* reset ext/status interrupts */
	scc_wr(c, 0, 0x10);
	irq_unlock(key);
	return 0;
}

static DEVICE_API(uart, scc_api) = {
	.poll_in = scc_poll_in,
	.poll_out = scc_poll_out,
};

/* Channel A registers are at +2 (control) / +6 (data), B at +0 / +4. */
#define SCC_CHAN_INIT(n)                                                        \
	static const struct scc_config scc_cfg_##n = {                         \
		.chan = DT_INST_REG_ADDR(n),                                    \
		.rd_ctl = SCC_RD + (DT_INST_REG_ADDR(n) == 0 ? 2 : 0),          \
		.rd_data = SCC_RD + (DT_INST_REG_ADDR(n) == 0 ? 6 : 4),         \
		.wr_ctl = SCC_WR + (DT_INST_REG_ADDR(n) == 0 ? 2 : 0),          \
		.wr_data = SCC_WR + (DT_INST_REG_ADDR(n) == 0 ? 6 : 4),         \
		.baud = DT_INST_PROP_OR(n, current_speed, 9600),                \
	};                                                                     \
	DEVICE_DT_INST_DEFINE(n, scc_init, NULL, NULL, &scc_cfg_##n,           \
			      PRE_KERNEL_1, CONFIG_SERIAL_INIT_PRIORITY, &scc_api);

DT_INST_FOREACH_STATUS_OKAY(SCC_CHAN_INIT)
