/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief NCR 5380 / 53C80 register numbers and bits.
 *
 * Sources: NCR 5380 SCSI Protocol Controller data sheet (register
 * semantics), cross-checked against the SE ROM SCSI Manager
 * (mac_rom se/os/scsi_mgr.s:30-48, 412-480, MIT) and MAME
 * src/devices/machine/ncr5380.cpp. Shared with the test register model.
 */

#ifndef MAC_NCR5380_REGS_H_
#define MAC_NCR5380_REGS_H_

/* Register numbers (address = base + (n << reg-shift), writes + write-offset) */
#define NCR5380_CSD  0 /* r: current SCSI data */
#define NCR5380_ODR  0 /* w: output data */
#define NCR5380_ICR  1 /* rw: initiator command */
#define NCR5380_MR   2 /* rw: mode */
#define NCR5380_TCR  3 /* rw: target command */
#define NCR5380_CSR  4 /* r: current SCSI bus status */
#define NCR5380_SER  4 /* w: select enable */
#define NCR5380_BSR  5 /* r: bus and status */
#define NCR5380_SDS  5 /* w: start DMA send */
#define NCR5380_IDR  6 /* r: input data */
#define NCR5380_SDTR 6 /* w: start DMA target receive */
#define NCR5380_RPI  7 /* r: reset parity/interrupt */
#define NCR5380_SDIR 7 /* w: start DMA initiator receive */

/* ICR */
#define NCR5380_ICR_RST  0x80
#define NCR5380_ICR_AIP  0x40 /* r: arbitration in progress */
#define NCR5380_ICR_LA   0x20 /* r: lost arbitration */
#define NCR5380_ICR_ACK  0x10
#define NCR5380_ICR_BSY  0x08
#define NCR5380_ICR_SEL  0x04
#define NCR5380_ICR_ATN  0x02
#define NCR5380_ICR_DBUS 0x01 /* assert data bus */
#define NCR5380_ICR_WMASK 0x9f /* bits that read back what was written */

/* MR */
#define NCR5380_MR_BLOCK  0x80
#define NCR5380_MR_TARGET 0x40
#define NCR5380_MR_PCHK   0x20
#define NCR5380_MR_PINT   0x10
#define NCR5380_MR_EOPINT 0x08
#define NCR5380_MR_MONBSY 0x04
#define NCR5380_MR_DMA    0x02
#define NCR5380_MR_ARB    0x01

/* TCR */
#define NCR5380_TCR_LBS 0x80 /* r: last byte sent (53C80) */
#define NCR5380_TCR_REQ 0x08
#define NCR5380_TCR_MSG 0x04
#define NCR5380_TCR_CD  0x02
#define NCR5380_TCR_IO  0x01

/* CSR */
#define NCR5380_CSR_RST 0x80
#define NCR5380_CSR_BSY 0x40
#define NCR5380_CSR_REQ 0x20
#define NCR5380_CSR_MSG 0x10
#define NCR5380_CSR_CD  0x08
#define NCR5380_CSR_IO  0x04
#define NCR5380_CSR_SEL 0x02
#define NCR5380_CSR_DBP 0x01
#define NCR5380_CSR_PHASE(csr) (((csr) >> 2) & 7)

/* BSR */
#define NCR5380_BSR_EDMA 0x80
#define NCR5380_BSR_DRQ  0x40
#define NCR5380_BSR_PERR 0x20
#define NCR5380_BSR_IRQ  0x10
#define NCR5380_BSR_PM   0x08 /* phase match */
#define NCR5380_BSR_BERR 0x04
#define NCR5380_BSR_ATN  0x02
#define NCR5380_BSR_ACK  0x01

#endif /* MAC_NCR5380_REGS_H_ */
