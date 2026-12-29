/*
 * Entropy driver for the compact Macintosh (no hardware RNG).
 *
 * NOT CRYPTOGRAPHICALLY SECURE. The purpose is that TCP initial sequence
 * numbers, ephemeral ports and DHCP transaction ids differ between boots
 * and between machines (Zephyr's TEST_RANDOM_GENERATOR gives the same
 * sequence on every boot).
 *
 * The CPU, the VIA timers and the video/VBL timing are all derived from
 * the same 15.6672 MHz crystal, so a timing loop on the Mac alone yields
 * almost nothing. Real jitter comes from clocks the Mac does not own:
 *  - the ADB transceiver (its own PIC oscillator) and the keyboard,
 *    sampled at every shift-register interrupt and key event,
 *  - the BlueSCSI's RP2040 (SCSI command completion times),
 *  - network traffic (DaynaPORT frame arrival),
 * each sampled with the VIA Timer 2 cycle counter (783.36 kHz). Static,
 * per-boot or per-machine inputs are mixed in too: the RTC time the ROM
 * read at boot (ZBoot boot-info), the key map and ROM stack at boot, and
 * the DaynaPORT MAC address.
 *
 * Pool: four 32-bit words. Each input word is mixed with the cycle count,
 * passed through the murmur3 finaliser and XORed into one pool word
 * (round robin). Output: a xoshiro128++ generator whose state is XORed
 * with the (finalised) pool and a fresh cycle sample before every request.
 *
 * Timing events (mac_entropy_add_timing) come from interrupt handlers, up
 * to a few hundred per second from ADB alone, so they take a cheap path:
 * the raw VIA Timer 2 count (two register reads, no lock, no 64-bit
 * extension) folded in with add/rotate/xor only. The murmur3 finaliser's
 * 32-bit multiplies are library calls on the 68000 (__mulsi3, ~250 cycles
 * each); they run once per request in fill() instead of once per event.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT apple_mac_jitter_entropy

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/sys/util.h>
#include <string.h>

#include <mac/entropy.h>
#include <mac/bootinfo.h>
#ifdef CONFIG_SOC_FAMILY_MAC68K
#include <mac/via.h>
#endif

static uint32_t pool[4];
static uint32_t gen[4];
static uint32_t pool_pos;
static uint32_t events;

static inline uint32_t rotl(uint32_t x, int k)
{
	return (x << k) | (x >> (32 - k));
}

static inline uint32_t fmix32(uint32_t h)
{
	h ^= h >> 16;
	h *= 0x85ebca6bU;
	h ^= h >> 13;
	h *= 0xc2b2ae35U;
	h ^= h >> 16;
	return h;
}

/* Caller holds the IRQ lock. */
static void mix_word(uint32_t w)
{
	uint32_t i = pool_pos++ & 3U;

	pool[i] = rotl(pool[i], 7) ^ fmix32(w + 0x9e3779b9U * (i + 1U) + pool[(i + 1U) & 3U]);
	events++;
}

/*
 * Cheap event sample: the free-running VIA Timer 2 (783.36 kHz, the cycle
 * counter of drivers/timer/mac_via_timer.c). Only the phase matters for
 * jitter, so the 16-bit count is enough and torn reads are harmless. Reading
 * T2C-L clears the T2 IFR flag, whose interrupt is never enabled.
 */
static inline uint32_t cycle_sample(void)
{
#ifdef CONFIG_SOC_FAMILY_MAC68K
	return mac_via_read(MAC_VIA_T2CL) | ((uint32_t)mac_via_read(MAC_VIA_T2CH) << 8);
#else
	return k_cycle_get_32();
#endif
}

/* Caller holds the IRQ lock. No multiplies: see the top of the file. */
static inline void mix_word_fast(uint32_t w)
{
	uint32_t i = pool_pos++ & 3U;

	pool[i] = rotl(pool[i], 7) ^ (w + pool[(i + 1U) & 3U]);
	events++;
}

static uint32_t xoshiro_next(void)
{
	uint32_t result = rotl(gen[0] + gen[3], 7) + gen[0];
	uint32_t t = gen[1] << 9;

	gen[2] ^= gen[0];
	gen[3] ^= gen[1];
	gen[1] ^= gen[2];
	gen[0] ^= gen[3];
	gen[2] ^= t;
	gen[3] = rotl(gen[3], 11);
	return result;
}

void mac_entropy_add(const void *data, size_t len)
{
	const uint8_t *p = data;
	unsigned int key = irq_lock();

	while (len > 0) {
		uint32_t w = k_cycle_get_32();
		size_t n = MIN(len, 4U);

		for (size_t i = 0; i < n; i++) {
			w ^= (uint32_t)p[i] << (8U * i);
		}
		mix_word(w);
		p += n;
		len -= n;
	}
	irq_unlock(key);
}

void mac_entropy_add_timing(uint32_t tag)
{
	unsigned int key = irq_lock();

	mix_word_fast(cycle_sample() ^ rotl(tag, 16));
	irq_unlock(key);
}

static void fill(uint8_t *buf, uint16_t len)
{
	unsigned int key = irq_lock();

	mix_word(k_cycle_get_32());
	for (uint32_t i = 0; i < 4; i++) {
		/* the fast path left the pool unhashed: finalise it here */
		gen[i] ^= fmix32(pool[i] + 0x9e3779b9U * (i + 1U));
	}
	if ((gen[0] | gen[1] | gen[2] | gen[3]) == 0U) {
		gen[0] = 1U; /* xoshiro must not be all zero */
	}
	while (len > 0) {
		uint32_t r = xoshiro_next();
		uint16_t n = MIN(len, 4U);

		memcpy(buf, &r, n);
		buf += n;
		len -= n;
	}
	/* Do not hand out the same stream twice: fold output back. */
	mix_word(xoshiro_next());
	irq_unlock(key);
}

static int mac_jitter_get_entropy(const struct device *dev, uint8_t *buf, uint16_t len)
{
	ARG_UNUSED(dev);
	fill(buf, len);
	return 0;
}

static int mac_jitter_get_entropy_isr(const struct device *dev, uint8_t *buf, uint16_t len,
				      uint32_t flags)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(flags);
	fill(buf, len);
	return len;
}

static int mac_jitter_init(const struct device *dev)
{
	ARG_UNUSED(dev);

#ifdef CONFIG_SOC_FAMILY_MAC68K
	const struct zboot_info *bi = mac_bootinfo();

	if (bi != NULL) {
		/* RTC seconds (changes every boot), key map, ROM state. */
		mac_entropy_add(bi, sizeof(*bi));
	}
#endif
	/* Boot time in cycles: varies a little with SCSI/ROM timing. */
	mac_entropy_add_timing(0x5A455048U);
	return 0;
}

static DEVICE_API(entropy, mac_jitter_api) = {
	.get_entropy = mac_jitter_get_entropy,
	.get_entropy_isr = mac_jitter_get_entropy_isr,
};

DEVICE_DT_INST_DEFINE(0, mac_jitter_init, NULL, NULL, NULL, PRE_KERNEL_2,
		      CONFIG_ENTROPY_INIT_PRIORITY, &mac_jitter_api);
