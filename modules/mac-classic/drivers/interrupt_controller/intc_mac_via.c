/*
 * VIA 6522 as a second-level interrupt controller (compact Macintosh).
 *
 * The VIA /IRQ drives CPU level 1 (autovector 25). The SCC drives level 2.
 * The interrupt priority encoder ORs both, so if the VIA and the SCC request
 * at the same time the CPU sees level 3 (docs/hardware-reference.md
 * "Interrupts", MAME mac128.cpp 436-460). Level 3 is therefore dispatched as
 * "VIA, then level 2".
 *
 * Each IFR bit (0..6) is one second-level line. Enabling a line sets its IER
 * bit; the leaf driver clears its own IFR flag in its ISR.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT apple_mac_via

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/irq.h>
#include <zephyr/irq_nextlevel.h>
#include <zephyr/sw_isr_table.h>
#include <zephyr/devicetree/interrupt_controller.h>
#include <zephyr/dt-bindings/interrupt-controller/m68k.h>
#include <zephyr/sys/util.h>

#include <mac/via.h>

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "exactly one VIA supported");
BUILD_ASSERT(CONFIG_MAX_IRQ_PER_AGGREGATOR >= MAC_VIA_NUM_LINES,
	     "VIA needs 7 second-level lines");

#define VIA_LEVEL3_VECTOR M68K_IRQ_AUTOVECTOR(3)
#define SCC_LEVEL2_VECTOR M68K_IRQ_AUTOVECTOR(2)

static const struct _isr_table_entry *const via_isr_base =
	&_sw_isr_table[INTC_INST_ISR_TBL_OFFSET(0)];

static void via_intr_enable(const struct device *dev, uint32_t line)
{
	ARG_UNUSED(dev);
	if (line < MAC_VIA_NUM_LINES) {
		mac_via_write(MAC_VIA_IER, 0x80 | BIT(line));
	}
}

static void via_intr_disable(const struct device *dev, uint32_t line)
{
	ARG_UNUSED(dev);
	if (line < MAC_VIA_NUM_LINES) {
		mac_via_write(MAC_VIA_IER, BIT(line));
	}
}

static unsigned int via_intr_get_state(const struct device *dev)
{
	ARG_UNUSED(dev);
	return (mac_via_read(MAC_VIA_IER) & 0x7f) != 0U;
}

static int via_intr_get_line_state(const struct device *dev, unsigned int line)
{
	ARG_UNUSED(dev);
	if (line >= MAC_VIA_NUM_LINES) {
		return 0;
	}
	return (mac_via_read(MAC_VIA_IER) & BIT(line)) != 0U;
}

static const struct irq_next_level_api via_api = {
	.intr_enable = via_intr_enable,
	.intr_disable = via_intr_disable,
	.intr_get_state = via_intr_get_state,
	.intr_get_line_state = via_intr_get_line_state,
};

/* Dispatch every pending, enabled VIA source (bounded number of rounds). */
static void via_isr(const void *arg)
{
	ARG_UNUSED(arg);

	for (int round = 0; round < 4; round++) {
		uint8_t pending = mac_via_read(MAC_VIA_IFR) & mac_via_read(MAC_VIA_IER) & 0x7f;

		if (pending == 0U) {
			return;
		}
		/*
		 * Lowest line first. A shift loop over the 7 bits instead of
		 * find_lsb_set(), which is a libgcc call (__ffssi2, ~200
		 * cycles) on the 68000.
		 */
		const struct _isr_table_entry *e = via_isr_base;

		for (; pending != 0U; pending >>= 1, e++) {
			if ((pending & 1U) != 0U) {
				e->isr(e->arg);
			}
		}
	}
}

/* Level 3 = VIA and SCC together. */
static void via_level3_isr(const void *arg)
{
	const struct _isr_table_entry *scc = &_sw_isr_table[SCC_LEVEL2_VECTOR];

	via_isr(arg);
	/* Only forward if an SCC handler was connected to level 2. */
	if (scc->isr != z_irq_spurious) {
		scc->isr(scc->arg);
	}
}

static int via_init(const struct device *dev)
{
	ARG_UNUSED(dev);

	/* All sources off, all flags cleared. */
	mac_via_write(MAC_VIA_IER, 0x7f);
	mac_via_write(MAC_VIA_IFR, 0x7f);

	IRQ_CONNECT(DT_INST_IRQN(0), 0, via_isr, DEVICE_DT_INST_GET(0), 0);
	IRQ_CONNECT(VIA_LEVEL3_VECTOR, 0, via_level3_isr, DEVICE_DT_INST_GET(0), 0);
	irq_enable(DT_INST_IRQN(0));
	irq_enable(VIA_LEVEL3_VECTOR);
	return 0;
}

DEVICE_DT_INST_DEFINE(0, via_init, NULL, NULL, NULL, PRE_KERNEL_1,
		      CONFIG_INTC_INIT_PRIORITY, &via_api);

IRQ_PARENT_ENTRY_DEFINE(mac_via, DEVICE_DT_INST_GET(0), DT_INST_IRQN(0),
			INTC_INST_ISR_TBL_OFFSET(0), 2);
