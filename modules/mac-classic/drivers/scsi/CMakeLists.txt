# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(scsi_common.c)
zephyr_library_sources_ifdef(CONFIG_SCSI_NCR5380 scsi_ncr5380.c)
zephyr_library_sources_ifdef(CONFIG_SCSI_SHELL scsi_shell.c)
