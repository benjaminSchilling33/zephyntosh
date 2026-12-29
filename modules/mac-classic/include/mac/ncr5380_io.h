/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Register access abstraction for the NCR 5380 driver.
 *
 * On hardware the driver uses sys_read8()/sys_write8() on the addresses
 * computed from the devicetree (Mac: read base+0x10*n, write base+0x10*n+1,
 * DACK read base+0x260, DACK write base+0x201). With
 * CONFIG_SCSI_NCR5380_IO_HOOKS=y the same addresses are passed to
 * functions provided by the application instead (the unit tests attach a
 * model of the chip, the bus and the targets there).
 */

#ifndef MAC_NCR5380_IO_H_
#define MAC_NCR5380_IO_H_

#include <stdint.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/toolchain.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(CONFIG_SCSI_NCR5380_IO_HOOKS)

/** Provided by the application when CONFIG_SCSI_NCR5380_IO_HOOKS=y. */
uint8_t ncr5380_io_read8(mem_addr_t addr);
/** Provided by the application when CONFIG_SCSI_NCR5380_IO_HOOKS=y. */
void ncr5380_io_write8(uint8_t val, mem_addr_t addr);

#else

static ALWAYS_INLINE uint8_t ncr5380_io_read8(mem_addr_t addr)
{
	return sys_read8(addr);
}

static ALWAYS_INLINE void ncr5380_io_write8(uint8_t val, mem_addr_t addr)
{
	sys_write8(val, addr);
}

#endif

#ifdef __cplusplus
}
#endif

#endif /* MAC_NCR5380_IO_H_ */
