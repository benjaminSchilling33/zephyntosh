# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources_ifdef(CONFIG_FLASH_SCSI_DISK flash_scsi_disk.c)
