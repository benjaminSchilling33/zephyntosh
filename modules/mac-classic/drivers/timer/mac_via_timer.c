/*
 * Zephyr system timer for the compact Macintosh.
 *
 *  - Ticks: VIA Timer 1 in free-run mode (ACR[7:6] = 01, no PB7 output),
 *    one interrupt per kernel tick (non-tickless). Period = latch + 2 VIA
 *    clocks (R6522; also how Snow models it), so latch = cycles - 2.
 *  - Cycle counter: VIA Timer 2 left free running (one-shot mode keeps
 *    decrementing and wraps at 0xFFFF; its interrupt stays disabled). It is
 *    extended to 32/64 bits in software; each tick (at most 65535 VIA clocks,
 *    i.e. at least 12 Hz) folds the elapsed T2 count in, so it never wraps
 *    unnoticed.
 *
 * Reading T1C-L would clear the T1 flag (and lose a tick), which is why the
 * cycle counter uses T2. T2 is therefore reserved for this driver.
 *
 * T1 sets one flag however many periods passed: when interrupts were locked
 * for longer than a tick (e.g. the floppy driver while a sector passes under
 * the head), the ISR announces every tick that elapsed according to the
 * cycle counter, so kernel time does not fall behind, and
 * sys_clock_elapsed() reports the ticks not announced yet. The cycle
 * counter must be read (folded) at least once per T2 wrap (65536 VIA
 * clocks, about 84 ms) while interrupts are locked.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT apple_mac_via_timer

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/timer/system_timer.h>
#include <zephyr/init.h>
#include <zephyr/irq.h>
#include <zephyr/spinlock.h>

#include <mac/via.h>

#define TIMER_IRQ DT_IRQN(DT_CHOSEN(zephyr_system_timer))

#define CYC_PER_TICK (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / CONFIG_SYS_CLOCK_TICKS_PER_SEC)

BUILD_ASSERT(CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC == MAC_VIA_CLOCK_HZ,
	     "cycle clock must be the VIA clock");
BUILD_ASSERT((CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC % CONFIG_SYS_CLOCK_TICKS_PER_SEC) == 0,
	     "tick rate must divide the VIA clock exactly");
BUILD_ASSERT(CYC_PER_TICK > 2 && CYC_PER_TICK <= 0xFFFF, "tick period out of T1 range");

static struct k_spinlock lock;
static uint64_t cycle_acc;   /* VIA clocks elapsed up to t2_last */
static uint16_t t2_last;     /* T2 count at the last fold */
static uint64_t announced;   /* VIA clocks of the ticks announced so far */

static uint16_t t2_read(void)
{
	uint8_t hi, lo, hi2;

	do {
		hi = mac_via_read(MAC_VIA_T2CH);
		lo = mac_via_read(MAC_VIA_T2CL);
		hi2 = mac_via_read(MAC_VIA_T2CH);
	} while (hi != hi2);
	return ((uint16_t)hi << 8) | lo;
}

/* Must hold lock. T2 counts down. */
static uint64_t fold_locked(void)
{
	uint16_t now = t2_read();

	cycle_acc += (uint16_t)(t2_last - now);
	t2_last = now;
	return cycle_acc;
}

static void via_t1_isr(const void *arg)
{
	ARG_UNUSED(arg);

	(void)mac_via_read(MAC_VIA_T1CL); /* clears the T1 flag */

	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t due = (uint32_t)(fold_locked() - announced);
	int32_t ticks = 0;

	/* usually one pass (no 64-bit division on the 68000 in the ISR) */
	while (due >= CYC_PER_TICK) {
		due -= CYC_PER_TICK;
		announced += CYC_PER_TICK;
		ticks++;
	}
	k_spin_unlock(&lock, key);

	sys_clock_announce(ticks);
}

/*
 * Ticks that have passed but are not announced yet (non-zero only while
 * interrupts are or were just locked): timeouts set meanwhile, e.g. by
 * another interrupt handler that runs before the T1 one, then count from
 * the real time rather than from the last announced tick.
 */
uint32_t sys_clock_elapsed(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t due = (uint32_t)(fold_locked() - announced);
	uint32_t ticks = 0;

	while (due >= CYC_PER_TICK) {
		due -= CYC_PER_TICK;
		ticks++;
	}
	k_spin_unlock(&lock, key);
	return ticks;
}

uint64_t sys_clock_cycle_get_64(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint64_t c = fold_locked();

	k_spin_unlock(&lock, key);
	return c;
}

uint32_t sys_clock_cycle_get_32(void)
{
	return (uint32_t)sys_clock_cycle_get_64();
}

static int mac_via_timer_init(void)
{
	const uint16_t latch = CYC_PER_TICK - 2;

	/* T1 continuous interrupts, PB7 output off; T2 one-shot (timed). */
	mac_via_update(MAC_VIA_ACR, 0xE0, 0x40);
	mac_via_write(MAC_VIA_IER, BIT(MAC_VIA_IRQ_T1) | BIT(MAC_VIA_IRQ_T2));

	/* T2: start free running from 0xFFFF. */
	mac_via_write(MAC_VIA_T2CL, 0xFF);
	mac_via_write(MAC_VIA_T2CH, 0xFF);
	t2_last = t2_read();
	cycle_acc = 0;
	announced = 0;

	IRQ_CONNECT(TIMER_IRQ, 0, via_t1_isr, NULL, 0);

	/* Writing T1C-H loads the counter from the latch and starts T1. */
	mac_via_write(MAC_VIA_T1CL, latch & 0xFF);
	mac_via_write(MAC_VIA_T1CH, latch >> 8);
	(void)mac_via_read(MAC_VIA_T1CL);

	irq_enable(TIMER_IRQ);
	return 0;
}

SYS_INIT(mac_via_timer_init, PRE_KERNEL_2, CONFIG_SYSTEM_CLOCK_INIT_PRIORITY);
