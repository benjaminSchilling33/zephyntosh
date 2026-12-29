/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Flash API on a SCSI disk (the ZBoot boot disk), with slot remapping.
 *
 * drivers/flash/flash_scsi_disk.c presents the boot disk as a flash device:
 * flash offset = disk byte offset, erase = fill with 0xff. If the devicetree
 * has slot0_partition and slot1_partition of equal size on this device,
 * the two areas can be swapped at run time: with swap on, flash accesses to
 * slot0 go to the disk area of slot1 and the other way round. ZBoot can boot
 * from either area (the boot control block, include/mac/zboot_ota.h), so the
 * remap lets MCUmgr see the running image as slot0 regardless of where it
 * lives on disk, like after an MCUboot swap.
 */

#ifndef MAC_SCSI_DISK_FLASH_H_
#define MAC_SCSI_DISK_FLASH_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Disk block size; the driver only supports 512-byte blocks. */
#define SCSI_DISK_FLASH_BLOCK 512U

/**
 * @brief Swap the disk areas behind slot0 and slot1.
 *
 * Call before anything opens the slots (the OTA code does this from a
 * SYS_INIT hook). @retval -ENOTSUP no equal-size slot pair in devicetree.
 */
int scsi_disk_flash_set_swap(const struct device *dev, bool swap);

/** @return true if slot0 is currently mapped to the slot1 disk area. */
bool scsi_disk_flash_get_swap(const struct device *dev);

/** @return SCSI ID of the disk (from ZBoot's boot info, else devicetree). */
uint8_t scsi_disk_flash_target(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* MAC_SCSI_DISK_FLASH_H_ */
