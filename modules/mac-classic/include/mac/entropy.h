/*
 * Entropy pool for the compact Mac (drivers/entropy/entropy_mac_jitter.c).
 *
 * Drivers feed events whose timing is not derived from the Mac's own
 * crystal (ADB transceiver, keyboard, BlueSCSI, network). The pool is NOT
 * cryptographically secure; see the driver for details.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAC_ENTROPY_H_
#define MAC_ENTROPY_H_

#include <stddef.h>
#include <stdint.h>

#ifdef CONFIG_ENTROPY_MAC_JITTER
/* Mix `len` bytes into the pool. ISR safe. */
void mac_entropy_add(const void *data, size_t len);
/* Mix the current cycle count and a caller-chosen tag/value. ISR safe. */
void mac_entropy_add_timing(uint32_t tag);
#else
static inline void mac_entropy_add(const void *data, size_t len)
{
	(void)data;
	(void)len;
}
static inline void mac_entropy_add_timing(uint32_t tag)
{
	(void)tag;
}
#endif

#endif /* MAC_ENTROPY_H_ */
