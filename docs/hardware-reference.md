---
title: "Hardware reference"
description: "Reference for the two boards mac_classic and mac_se: CPU and clocks, memory map, VIA, SCC, NCR 5380, ADB transceiver, video, supported features, connections, and the sources of each fact."
---

# Hardware reference

This page describes the hardware that Zephyntosh runs on, as the two boards
of the [mac-classic module](module.md) see it: `mac_classic` (the Macintosh
Classic) and `mac_se` (the Macintosh SE and SE FDHD). It follows the shape
of a Zephyr board page: overview, hardware, supported features, connections,
programming and debugging, references.

!!! note "How facts are marked"

    Every table has a **Source** column or names its sources above it. A
    fact with a source was checked against that source (the ROM source
    `mac_rom`, MAME, Snow, the BlueSCSI firmware). A fact marked **not
    verified** is an assumption or a datasheet value that no such source
    confirms; "Classic: not verified" means that the SE behaviour is known
    and the Classic is assumed to match. What the real Mac has confirmed is
    listed in [Supported features](#supported-features) and
    [Not verified on the real Mac](#not-verified-on-the-real-mac). The
    sources and their versions are in [References](#references); the code
    comments carry the citations with line numbers.

Addresses are 24-bit 68000 bus addresses. "VBase" is the VIA base
`0xEFE1FE`. "SE" means the Macintosh SE and SE FDHD, "Classic" the Macintosh
Classic (M1420).

## Overview

Both boards use the SoC `mac68k_se` (family `mac68k`): a 68000 with a VIA
6522, an SCC 8530, an NCR 5380 or 53C80 SCSI controller, the ADB transceiver
and the built-in 512 × 342 1-bit screen. Their devicetrees differ only in
the model name; the shared part is
[`dts/m68k/apple/mac68k_se.dtsi`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/dts/m68k/apple/mac68k_se.dtsi).

The following table shows where each board runs.

| Board | Machine | Runs on |
|---|---|---|
| `mac_classic` | Macintosh Classic, 4 MB | the real Mac |
| `mac_se` | Macintosh SE or SE FDHD, 4 MB | [Snow](glossary.md#snow), which emulates an SE FDHD |

Zephyr owns the whole machine after [ZBoot](boot.md) has loaded it: no ROM
or Mac OS code runs until the next reboot. Why the SE stands in for the
Classic in the emulator is explained in [Design](design.md#key-decisions).

## Hardware

### CPU and clocks

The following table lists the processor and the clocks derived from the
15.6672 MHz crystal.

| Item | Value | Source |
|---|---|---|
| CPU | MC68000, 24-bit address bus, 16-bit data bus. No VBR, no MMU. Address error on odd word and long accesses. | 68000 architecture |
| CPU clock C7M | 15.6672 MHz / 2 = 7.8336 MHz | MAME `mac128.cpp` |
| C3.7M (SCC PCLK and RTxC) | 15.6672 MHz × 15/64 = 3.672 MHz | MAME `mac128.cpp` |
| VIA clock ("E clock") | C7M / 10 = 783.36 kHz (1.2766 µs) | `mac_rom` `include/hwregs.inc` (`TicksPr100`) |
| VIA access | Synchronous to the E clock through /VPA: each access costs about 1 to 2 µs | MAME `mac128.cpp` (`vpa_sync`) |
| Video DMA stall | During a visible scan line the CPU loses 128 of 352 C7M cycles, plus 4 cycles per line for sound. Averaged over a frame that is about 35 % of the bus cycles. | MAME `mac128.cpp` (model) |
| Video timing | 704 pixels × 370 lines per frame (512 × 342 visible, 28 lines of vertical blanking), about 60.15 Hz | MAME `mac128.cpp` |

In practice memory-bound code gets about 5 MHz of effective 68000.

### Memory map

The following table is the physical memory map of the SE and the Classic
with 4 MB. How Zephyr divides the RAM is in
[ZBoot: memory map](boot.md#memory-map).

| Range | Device | Notes | Source |
|---|---|---|---|
| `0x000000-0x3FFFFF` | RAM (4 MB) | Mirrored when smaller. After reset the ROM is overlaid here until the first access to the ROM range ([ROM overlay](#rom-overlay)). | `mac_rom` `include/hwregs.inc`; MAME `mac128.cpp` |
| `0x400000-0x4FFFFF` | ROM | SE: 256 KB. Classic: 512 KB (`341-0813`); the upper half holds the System 6.0.3 ROM disk. The address window of the ROM disk is **not verified**. | MAME `mac128.cpp` |
| `0x580000-0x5FFFFF` | NCR 5380 (SE), NCR 53C80 (Classic) | See [NCR 5380](#ncr-5380). | `mac_rom` `se/boot/boot_install.s`, `se/os/scsi_mgr.s`; MAME `mac128.cpp` (`macse_scsi_r/w`) |
| `0x900000-0x9FFFFF` | SCC read (`SCCRd` = `0x9FFFF8`) | Upper byte lane. | `mac_rom` `include/hwregs.inc`, `include/lowmem_se.inc`; MAME |
| `0xB00000-0xBFFFFF` | SCC write (`SCCWr` = `0xBFFFF9`) | Lower byte lane. | `mac_rom` `include/hwregs.inc`; MAME |
| `0xD00000-0xDFFFFF` | IWM (SE), SWIM (SE FDHD, Classic) | Base `0xDFE1FF`, 16 locations `0x200` apart. Driver: [Floppy disks](floppy.md). | `mac_rom` `include/hwregs.inc`, `se/boot/boot_install.s`; MAME |
| `0xE80000-0xEFFFFF` | VIA (R6522 or 65C22) | See [VIA](#via). | `mac_rom` `include/hwregs.inc`, `include/sysequ.inc` |
| `0xFFFFF0-0xFFFFFF` | Autovector (IACK) space | The function code lines of the 68000 are unused; interrupts are autovectored. | MAME `mac128.cpp` |

The range `0x600000-0x7FFFFF` of the Macintosh Plus and 128K (RAM while the
overlay is on) does not exist in the SE map (MAME `mac128.cpp`).

### ROM overlay

* **SE.** At reset the ROM is mapped at address 0, so the 68000 can fetch
  its initial stack pointer and program counter. The first access to
  `0x400000-0x4FFFFF` switches the overlay off. The initial PC points into
  the ROM range, so RAM is at 0 from the first instruction on. VIA PA4 is
  not the overlay on the SE; it is the drive select (`vDriveSel`). Source:
  `mac_rom` `se/boot/vectors.s`, `include/sysequ.inc`.
* **MAME.** MAME models the SE and Classic slightly differently: any RAM
  write turns the overlay off, and the RESET instruction of the CPU turns
  it back on (`ram_w_se`, `cpu_reset_w` in `mac128.cpp`). MAME assumes the
  Classic behaves like the SE. The overlay mechanics of the Classic are
  **not verified**.
* **Consequence.** The ROM has switched the overlay off before ZBoot runs.
  The overlay matters only for a reboot.

!!! warning "Never execute `RESET` from code in RAM"

    If the overlay returns, the next instruction fetch from a low RAM
    address reads ROM. Zephyr reboots through the reset entry of the ROM
    instead ([ZBoot: how it works](boot.md#how-it-works)). That the overlay
    returns on `RESET` follows from MAME's model and is **not verified** on
    the real Mac.

### High memory

The ROM places the screen and sound buffers below the top of RAM (`MemTop`,
`0x400000` with 4 MB). Sources: `mac_rom` `se/boot/boot_install.s`
(`INITHIMEMGLOBALS`), `include/hwregs.inc`; MAME `mac128.cpp`.

| Address (4 MB) | Size | What | Formula |
|---|---|---|---|
| `0x3FFD00-0x3FFFE3` | 370 words (740 bytes) | Main sound buffer (`SoundLow`). The high byte of each word is the sound sample; one word is fetched per scan line. | `MemTop - 0x300` |
| `0x3FFC80` | 128 bytes | `SERegs`, the system-error save area of the ROM | none |
| `0x3FA700-0x3FFC7F` | 21 888 bytes | Main screen buffer (`ScreenLow`): 64 bytes per row, 342 rows, the most significant bit is the leftmost pixel, 1 = black | `MemTop - 0x5900` |
| `0x3FA100` | 740 bytes | Alternate sound buffer (selected by VIA PA3 = 0) | `MemTop - 0x5F00` |
| `0x3F2700-0x3F7C7F` | 21 888 bytes | Alternate screen buffer (selected by VIA PA6 = 0) | `MemTop - 0xD900` |

Zephyr uses only the main buffers: the VIA is set to show the main screen
(PA6 = 1) and to select the main sound buffer (PA3 = 1), and sound is off
(PB7 = 1).

### Low-memory globals

Low memory (`0x000` to about `0x2000`: vectors, trap tables, globals)
belongs to the ROM until ZBoot takes over. Zephyr is linked at address 0
and overwrites it. ZBoot reads the globals in the following table first;
the ones marked "boot-info" are copied into the boot-info block at
`0x3F0000`
([`include/mac/bootinfo.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/mac/bootinfo.h))
and are available through `mac_bootinfo()`.

| Global | Address | Use | Source |
|---|---|---|---|
| `MemTop` | `0x0108` | RAM size check in ZBoot (must be `0x400000`); boot-info | `mac_rom` `include/lowmem.inc` |
| `Ticks` | `0x016A` | 60 Hz counter for the key poll window of ZBoot | `mac_rom` `include/lowmem.inc` |
| `KeyMap` | `0x0174` | Keys held at the ZBoot prompt; boot-info | `mac_rom` `include/lowmem.inc` |
| `Time` | `0x020C` | Seconds since 1904 at boot; boot-info (there is no RTC driver) | `mac_rom` `include/lowmem.inc` |
| `SysZone` | `0x02A6` | Staging check in ZBoot (the image is staged above the system heap); boot-info | `mac_rom` `include/lowmem.inc` |
| `ROMBase` | `0x02AE` | ROM version at `ROMBase + 8`; boot-info | `mac_rom` `include/lowmem.inc`, `se/boot/vectors.s` |
| `ScrnBase` | `0x0824` | Frame buffer address (`0x3FA700`); boot-info | `mac_rom` `include/lowmem.inc` |
| `HWCfgFlags` | `0x0B22` | Bit 10 = ADB present; boot-info | `mac_rom` `include/lowmem.inc`, `se/boot/boot_install.s` |
| `SCSIDrvrs` | `0x0B2E` | Bitmap of the SCSI IDs whose driver the ROM loaded; boot-info | `mac_rom` `include/lowmem.inc` |
| `SCSIBase` | `0x0C00` | 5380 base that ZBoot quiesces (SE ROM: `0x5FF000`) | `mac_rom` `include/lowmem_se.inc`, `se/boot/boot_install.s` |
| `WarmStart` | `0x0CFC` | Zephyr writes `'WLSC'` before a reboot, so the ROM skips its RAM test | `mac_rom` `se/boot/boot_install.s` |
| `TimeDBRA`, `TimeSCCDB` | `0x0D00`, `0x0D02` | Delay loop counts per millisecond, calibrated by the ROM; boot-info (not used by a driver) | `mac_rom` `include/lowmem_se.inc`, `se/boot/boot_install.s` |

### Interrupts

The 68000 uses autovectors: vector = 24 + level, so level 1 is vector 25 at
address `0x64`. The following table lists the levels.

| Level | Source of the interrupt | Notes | Source |
|---|---|---|---|
| 1 | VIA /IRQ | All seven VIA sources; they are told apart by IFR and IER. | MAME `mac128.cpp`; `mac_rom` `se/hw/interrupts.s` |
| 2 | SCC /INT, and the 5380 IRQ when VIA PB6 = 0 | Zephyr keeps PB6 = 1 (5380 IRQ masked) and polls the SCC, so level 2 is unused. | MAME `mac128.cpp` |
| 3 | VIA and SCC at the same time (the encoder ORs the two lines) | The VIA driver dispatches level 3 as "VIA, then level 2". On the SE and Classic **not verified**. | MAME `mac128.cpp` |
| 4 to 7 | Programmer's switch (NMI) on the SE | The Classic has no programmer's switch: **not verified**. Level 7 is not connected and stays a fatal error. | none |

The VIA is a second-level interrupt controller: each bit of its interrupt
flag register (IFR) is one interrupt line. Sources: MAME `mac128.cpp`, the
R6522 datasheet.

| IFR and IER bit | VIA source | Use on the Mac | Use in Zephyr |
|---|---|---|---|
| 0 | CA2 | One-second clock from the RTC | none |
| 1 | CA1 | Vertical blanking, about 60.15 Hz | none |
| 2 | SR | ADB transceiver byte complete | [ADB driver](adb.md) |
| 3 | CB2 | ADB data line | none |
| 4 | CB1 | ADB clock line | none |
| 5 | T2 | Timer 2 | interrupt disabled; T2 is the cycle counter |
| 6 | T1 | Timer 1 | system tick, 120 Hz |
| 7 | none | IRQ summary on read, set and clear selector on write of IER | none |

The level-1 handler of the ROM calls one handler per interrupt and returns;
the Zephyr driver dispatches all pending lines in one pass
([Design](design.md#interrupts)).

### VIA

The VIA registers are `0x200` apart on the upper data byte (even
addresses): register n is at `VBase + (n << 9)`. Sources: `mac_rom`
`include/sysequ.inc`, `include/hwregs.inc`.

| Register | Number | Address |
|---|---|---|
| ORB and IRB (`vBufB`) | 0 | `0xEFE1FE` |
| ORA with handshake (unused) | 1 | `0xEFE3FE` |
| DDRB (`vDirB`) | 2 | `0xEFE5FE` |
| DDRA (`vDirA`) | 3 | `0xEFE7FE` |
| T1C-L | 4 | `0xEFE9FE` |
| T1C-H | 5 | `0xEFEBFE` |
| T1L-L | 6 | `0xEFEDFE` |
| T1L-H | 7 | `0xEFEFFE` |
| T2C-L | 8 | `0xEFF1FE` |
| T2C-H | 9 | `0xEFF3FE` |
| SR | 10 | `0xEFF5FE` |
| ACR | 11 | `0xEFF7FE` |
| PCR | 12 | `0xEFF9FE` |
| IFR | 13 | `0xEFFBFE` |
| IER | 14 | `0xEFFDFE` |
| ORA and IRA without handshake (`vBufA`) | 15 | `0xEFFFFE` |

**Port A.** The ROM sets DDRA = `0x7F` and writes `0x69`. Sources: `mac_rom`
`include/sysequ.inc`, `se/boot/boot_install.s`; MAME `mac_via_out_a_se`.

| Bit | Name | Direction | Meaning on the SE and Classic | Zephyr |
|---|---|---|---|---|
| 0 to 2 | `vSound` | out | Sound volume 0 to 7 | 0 |
| 3 | `vSndPg2` | out | 1 = main sound buffer. MAME's SE code describes it as the synchronous modem select of SCC channel A. | 1 |
| 4 | `vDriveSel` | out | Internal drive select (upper or lower drive). Classic: **not verified**. | used by the [floppy driver](floppy.md) |
| 5 | `vHeadSel` | out | Floppy SEL line | used by the floppy driver |
| 6 | `vPage2` | out | 1 = main screen buffer | 1 |
| 7 | `vSCCWrReq` | in | 0 = SCC channel A has a received byte | not used |

**Port B.** The ROM sets DDRB = `0xC7` and ORB = `0xC7`; its ADB
initialisation then makes PB4 and PB5 outputs. Sources: `mac_rom`
`se/boot/boot_install.s`, `se/os/adb_mgr.s`; MAME `mac_via_in_b_se`,
`mac_via_out_b_se`, `adbmodem.cpp`.

| Bit | Meaning on the SE and Classic | Direction | Zephyr |
|---|---|---|---|
| 0 | RTC data | in and out | not used |
| 1 | RTC clock | out | not used |
| 2 | RTC enable (0 = enabled) | out | stays 1 |
| 3 | ADB /INT from the transceiver (0 = asserted) | in | sampled by the ADB driver |
| 4 | ADB ST0 | out | ADB driver |
| 5 | ADB ST1 | out | ADB driver |
| 6 | SCSI IRQ mask (0 = 5380 IRQ enabled on level 2) | out | stays 1 (the drivers poll) |
| 7 | Sound enable (1 = off) | out | 1 |

**ACR and PCR.** Sources: `mac_rom` `se/os/adb_mgr.s`,
`se/boot/boot_install.s`; R6522 datasheet.

* ACR bits 7 and 6 select the Timer 1 mode. Zephyr uses `01`: continuous
  interrupts, PB7 output disabled. Mode `11` would toggle PB7, which is the
  sound enable (datasheet, **not verified**).
* ACR bit 5 selects the Timer 2 mode (0 = one-shot).
* ACR bits 4 to 2 select the shift register mode. ADB uses `111` (shift
  out under the external clock on CB1) and `011` (shift in under the
  external clock). The ROM switches between them by setting and clearing
  bit 4.
* ACR bits 1 and 0 (latching) are 0.
* PCR: the ROM clears the low nibble (the CA1 and CA2 control bits) in
  `VIATIMERENABLES`, and `INITADB` writes PCR = 0. Zephyr does not write
  PCR.

**Timers.** Both timers count the 783.36 kHz VIA clock. The free-run period
of Timer 1 is latch + 2 clocks: Snow models it that way, on the real Mac it
is **not verified** (an error would be 2 in 6528, 0.03 %). How Zephyr uses
the timers is in [Design](design.md#system-timer).

### SCC

The SCC (Zilog 8530) is read at `0x9FFFF8` and written at `0xBFFFF9`. The
following table gives the offsets from these two bases. Sources: `mac_rom`
`include/hwregs.inc`, `include/sysequ.inc`.

| Access | Channel B control | Channel A control | Channel B data | Channel A data |
|---|---|---|---|---|
| Read (`0x9FFFF8` +) | 0 | 2 | 4 | 6 |
| Write (`0xBFFFF9` +) | 0 | 2 | 4 | 6 |

Channel A is the modem port, channel B the printer port. The SCC needs
recovery time between accesses: the ROM inserts `MOVE.L (SP),(SP)` stalls
(`se/boot/boot_install.s`), the Zephyr driver a short delay loop.

The baud rate generator runs from PCLK = 3.672 MHz with the time constant
`TC = PCLK / (2 × 16 × baud) - 2`: 10 for 9600 baud, 0 for 57 600 baud
(57 375 baud, 0.4 % low). The clock source bit in WR14 and the resulting
baud rate are **not verified**: Snow ignores the baud rate registers, and
the real Mac has not been used with a serial cable.

### NCR 5380

Register n is read at `base + 0x10 × n` (even byte) and written at
`base + 0x10 × n + 1` (odd byte). Pseudo-DMA (DACK) accesses use the alias
at `base + 0x200`: reads at `+ 0x260`, writes at `+ 0x201`. The devicetree
uses the base `0x580000`; the SE ROM uses `0x5FF000`. Both decode to the
chip. Sources: `mac_rom` `include/hwregs.inc`, `se/os/scsi_mgr.s`; MAME
`macse_scsi_r/w`.

| n | Read | Write |
|---|---|---|
| 0 | CSD, current SCSI data | ODR, output data |
| 1 | ICR, initiator command | ICR |
| 2 | MR, mode | MR |
| 3 | TCR, target command | TCR |
| 4 | CSR, current bus status | SER, select enable |
| 5 | BSR, bus and status | start DMA send |
| 6 | IDR, input data | start DMA target receive |
| 7 | reset parity and interrupt | start DMA initiator receive |

The bit assignments come from the NCR 5380 datasheet and are consistent
with the operations of the ROM in `se/os/scsi_mgr.s`:

* **ICR** (write): 7 RST, 4 ACK, 3 BSY, 2 SEL, 1 ATN, 0 assert data bus.
  Read: 6 AIP, 5 LA.
* **MR**: 3 EOP interrupt enable, 2 monitor BSY, 1 DMA mode, 0 arbitrate.
* **TCR**: 3 REQ (target mode), 2 MSG, 1 C/D, 0 I/O.
* **CSR**: 7 RST, 6 BSY, 5 REQ, 4 MSG, 3 C/D, 2 I/O, 1 SEL, 0 DBP.
* **BSR**: 7 end of DMA, 6 DRQ, 5 parity error, 4 IRQ, 3 phase match,
  2 busy error, 1 ATN, 0 ACK.

**Pseudo-DMA handshake.** On the SE and Classic the glue logic gates DTACK
with DRQ on DACK accesses, so a "blind" transfer stalls the CPU until the
target is ready. If that takes too long, the access ends in a bus error;
the ROM installs a temporary bus-error handler around blind transfers
(`mac_rom` `se/os/scsi_mgr.s`; MAME `macscsi.cpp`). MAME models the timeout
as 16 µs; the real value is **not verified**. Which transfer mode Zephyr
uses, and why, is in
[SCSI and DaynaPORT](scsi-net.md#transfer-mode-on-the-real-mac).

### ADB transceiver

The ADB bit timing is done by a PIC1654S microcontroller, the ADB
transceiver (`342S0440-B`). The 68000 talks to it through the VIA shift
register (CB1 = clock from the transceiver, CB2 = data), the state outputs
ST0 and ST1 on PB4 and PB5, and the /INT input on PB3. Sources: MAME
`adbmodem.cpp`; `mac_rom` `se/os/adb_mgr.s`.

| ST1:ST0 | Meaning to the transceiver |
|---|---|
| `00` | State 0: receive a command byte from the VIA |
| `01` | State 1 ("even"): the transceiver sends a byte; /INT reports an error or a timeout |
| `10` | State 2 ("odd"): the transceiver sends a byte; /INT reports a service request |
| `11` | State 3: idle. The transceiver polls the last Talk command by itself and interrupts when a device answers. |

An ADB command byte is `address << 4 | command << 2 | register`, with
command 0 = SendReset and Flush, 2 = Listen, 3 = Talk. Talk register 0 is
therefore `(address << 4) | 0x0C`: `0x2C` for the keyboard, `0x3C` for the
mouse (`mac_rom` `se/os/adb_mgr.s`; Inside Macintosh V, chapter 20). The
protocol as the driver implements it is in [ADB](adb.md#protocol).

### Video and sound

The screen is 512 × 342 pixels, 1 bit per pixel, 64 bytes per row, in plain
RAM at `0x3FA700` ([High memory](#high-memory)). The video circuit scans it
out by itself; there is no video controller to program. Sound is a PWM
output fed from the sound buffer, one word per scan line. Zephyr switches
sound off (PB7 = 1, volume 0) and has no sound driver.

### SE and Classic

The following table lists the differences between the two machines that
matter for this port.

| Area | Macintosh SE | Macintosh Classic | Effect |
|---|---|---|---|
| ROM | 256 KB, version word `0276`; source in `mac_rom` | 512 KB (`341-0813`), with the System 6.0.3 ROM disk; no source available | ZBoot prints the ROM version. The SCSI boot code of the Classic ROM runs ZBoot on the real Mac. |
| RAM | 4 SIMMs, up to 4 MB | 1 MB on board plus an expansion card, up to 4 MB | Same map. ZBoot requires `MemTop == 0x400000`. |
| Overlay | First access to the ROM range switches it off | Assumed identical (MAME); **not verified** | Matters only for a reboot. |
| SCSI chip | NCR 5380 | NCR 53C80 (CMOS, register compatible; MAME `macclasc`) | None for programmed I/O. |
| SCSI IRQ | Gated to level 2 by PB6 | Same in MAME; on the Classic **not verified** | PB6 stays 1. |
| Floppy | IWM (SE), SWIM (SE FDHD) | SWIM and one SuperDrive | [Floppy disks](floppy.md) |
| ADB | 2 ports | 1 port, same transceiver (MAME `macclasc`) | None. |
| Serial | GPi (pin 7) wired | GPi not connected (MAME `mac128.cpp`) | No hardware handshake on the serial console. |
| VIA | Rockwell or VLSI CMOS 6522 | `338S6523`, assumed similar; **not verified** | None. |
| PA4 | Drive select | **Not verified** (one internal drive) | The floppy driver finds no second drive on the Classic in Snow. |
| Alternate screen and sound buffers | Present (`vPage2`) | **Not verified** | Only the main buffers are used. |
| Programmer's switch | Yes | No; **not verified** | Level 7 stays a fatal error. |
| Expansion | PDS slot | none | None. |
| Screen and sound buffer addresses | `MemTop - 0x5900`, `MemTop - 0x300` | Same (MAME uses one function for all compact Macs) | None. |

## Supported features

The following table lists the peripherals of the two boards, the driver
for each and whether it has run on the real Mac. The status terms are those
of [Requirements](requirements.md). Paths are relative to
`modules/mac-classic/`.

| Peripheral | Driver and compatible | Kconfig option | Status |
|---|---|---|---|
| VIA interrupt controller | `drivers/interrupt_controller/intc_mac_via.c`, `apple,mac-via` | `CONFIG_MAC_VIA_INTC` | <span class="status-hw">real Mac</span> |
| System timer (VIA Timer 1 tick, Timer 2 cycle counter) | `drivers/timer/mac_via_timer.c`, `apple,mac-via-timer` | `CONFIG_MAC_VIA_TIMER` | <span class="status-hw">real Mac</span>; drift not measured |
| Screen as a text console (85 × 34) | `drivers/console/mactext.c`, `apple,mac-video` | `CONFIG_MAC_TEXT_CONSOLE` | <span class="status-hw">real Mac</span> |
| ADB bus | `drivers/adb/adb_mac_via.c`, `apple,mac-adb` | `CONFIG_ADB`, `CONFIG_ADB_MAC_VIA` | <span class="status-hw">real Mac</span> |
| ADB keyboard | `drivers/input/input_adb_kbd.c`, `apple,adb-keyboard` | `CONFIG_INPUT_ADB_KBD` | <span class="status-hw">real Mac</span> |
| ADB mouse | `drivers/input/input_adb_mouse.c`, `apple,adb-mouse` | `CONFIG_INPUT_ADB_MOUSE` | <span class="status-emu">emulator</span>; the node is disabled in both boards |
| NCR 5380 SCSI host, programmed I/O | `drivers/scsi/scsi_ncr5380.c`, `ncr,5380` | `CONFIG_SCSI`, `CONFIG_SCSI_NCR5380` | <span class="status-hw">real Mac</span> |
| NCR 5380 pseudo-DMA | same driver | `CONFIG_SCSI_NCR5380_PDMA` | <span class="status-emu">emulator</span>; fails on the real Mac, off by default |
| DaynaPORT Ethernet (BlueSCSI v2 WiFi) | `drivers/ethernet/eth_daynaport.c`, `dayna,scsi-link` | `CONFIG_ETH_DAYNAPORT` | <span class="status-hw">real Mac</span> |
| Boot disk as a flash device (OTA) | `drivers/flash/flash_scsi_disk.c`, `zom,scsi-disk-flash` | `CONFIG_FLASH_SCSI_DISK` | <span class="status-hw">real Mac</span> |
| Internal floppy drive (IWM, SWIM) | `drivers/disk/disk_swim.c`, `apple,mac-swim` | `CONFIG_SWIM_FLOPPY` | <span class="status-emu">emulator</span> |
| Entropy from timing jitter (not cryptographic) | `drivers/entropy/entropy_mac_jitter.c`, `apple,mac-jitter-entropy` | `CONFIG_ENTROPY_MAC_JITTER` | <span class="status-hw">real Mac</span>; quality not evaluated |
| SCC serial port, channel A, polled | `drivers/serial/uart_mac_scc.c`, `apple,mac-scc-channel` | `CONFIG_UART_MAC_SCC` | <span class="status-emu">emulator</span>; baud rate not verified |
| Reboot through the ROM | `soc/apple/mac68k/soc.c` (`sys_arch_reboot()`) | `CONFIG_REBOOT` | <span class="status-emu">emulator</span> |

The following are not supported:

* Zephyr's display API: the `apple,mac-video` node is the `zephyr,display`
  chosen node, but only the text console uses it. Programs draw into the
  frame buffer directly.
* Sound.
* The real-time clock and the parameter RAM. The time at boot comes from
  the ROM through the boot-info block (`mac info` shows it).
* Interrupt-driven serial I/O and SCC channel B (the node is disabled).
* The 5380 interrupt and the programmer's switch.
* The external floppy drive.
* The Macintosh Plus and older: they have no ADB and a different overlay.

## Connections

The following table shows what is connected where.

| Port | Device | Notes |
|---|---|---|
| SCSI, ID 7 | The Mac itself (the host) | `host-id = <7>` |
| SCSI, ID 4 | [DaynaPORT](glossary.md#daynaport) of the BlueSCSI v2 (`NE4.hda`) | Fixed in the devicetree (`ethernet@4`); `reg = <0xff>` probes IDs 6 to 0 instead. |
| SCSI, any free ID from 0 to 6 | The Zephyr disk (`HD2_512.hda` in the example setup) | The ROM runs ZBoot from it. The flash driver takes the ID from the boot-info block; the devicetree default is 2. |
| SCSI, another ID | A Mac OS disk (optional) | Not touched by Zephyr. |
| ADB | Keyboard at address 2, mouse at address 3 | The Classic has one ADB port, the SE two. |
| Internal floppy connector | The SuperDrive (drive 0); the SE FDHD can have a second internal drive (drive 1) | The external drive port is not used. |
| Modem port (SCC channel A) | Serial console at 9600 baud, 8N1 | A mirror of the screen console for debugging; needs a Mini-DIN-8 cable. |
| Printer port (SCC channel B) | not used | |

The SD card files that make up the SCSI devices are described in
[Hardware setup](hardware.md#sd-card).

## Programming and debugging

There is nothing to flash: the image is a file.

* **First installation.** Copy `zephyr-mac.hda` to the SD card of the
  BlueSCSI: [Hardware setup](hardware.md#sd-card).
* **Updates.** Upload `zephyr-ota.bin` over the network:
  [OTA updates](ota.md).
* **Building.** [Development environment](development.md#building).

For debugging on the real Mac the screen is the only channel without a
serial cable:

* ZBoot shows `ZBOOT ERROR` with a hex value and returns to the ROM:
  [First boot](first-boot.md#if-it-does-not-boot).
* A fatal error in Zephyr prints the register dump of the m68k arch on the
  screen (and on SCC channel A), including the access address for bus and
  address errors ([Zephyr patches](patches.md#patches)).
* `mac info`, `scsi stats`, `dayna status` and `kernel threads` show the
  state of the drivers: [Shell commands](shell-commands.md).
* `log.txt` on the SD card is the log of the BlueSCSI.

In Snow the control port gives register dumps, breakpoints, memory access
and an instruction trace: [Emulator](emulator.md#control-commands). Snow
has no GDB stub.

## Not verified on the real Mac

The following hardware facts are in use but confirmed only by a source or
by Snow. What to check on a new setup is in the
[hardware checklist](hardware.md#hardware-checklist).

* The free-run period of VIA Timer 1 (latch + 2 clocks) and the drift of
  the system clock.
* The ROM version word of the Classic and the low-memory values its ROM
  sets (ZBoot prints them; they are not recorded here).
* The reboot through the reset entry of the Classic ROM with the
  `WarmStart` signature, and the `macos` flag across that warm start.
* The pseudo-DMA addresses and the bus-error timeout with the 53C80 and a
  BlueSCSI: pseudo-DMA is off because it failed on the real Mac.
* The SCC baud rate.
* On the Classic: the alternate screen buffer, the meaning of PA4, the
  absence of the programmer's switch, the overlay behaviour on `RESET`.
* The timing of the ADB transceiver ([ADB: limits](adb.md#limits)).

## References

The hardware facts on this page and in the drivers come from the following
sources. Line-level citations are in the code comments.

| Source | Version | Licence and use | Files used |
|---|---|---|---|
| [mac_rom](https://github.com/jonathanschilling/mac_rom), reverse-engineered and commented SE and Plus ROM source | not pinned | MIT. Some of its comments name VIA registers wrongly; this project goes by the instruction operands. | `include/hwregs.inc`, `include/sysequ.inc`, `include/lowmem.inc`, `include/lowmem_se.inc`, `se/boot/vectors.s`, `se/boot/boot_install.s`, `se/boot/boot_search.s`, `se/hw/interrupts.s`, `se/os/adb_mgr.s`, `se/os/scsi_mgr.s`, `se/os/scsi_boot.s` |
| [MAME](https://github.com/mamedev/mame) | master of 2026-12-28 | BSD-3-Clause. Behaviour reference. | `src/mame/apple/mac128.cpp`, `macscsi.cpp`, `adbmodem.cpp`, `macadb.cpp` |
| [Snow](https://github.com/twvd/snow) | commit `ff87e57` | MIT. Behaviour reference and the development emulator. | `core/src/mac/scsi/ethernet.rs`, `core/src/mac/adb/transceiver.rs`, `core/src/mac/via_common.rs` |
| [BlueSCSI v2 firmware](https://github.com/BlueSCSI/BlueSCSI-v2) | tag `v2026.08.17` | `network.c` and `network.h`: ISC; the rest GPL-3. Protocol reference only. | `lib/SCSI2SD/src/firmware/network.c`, `network.h`, `inquiry.c`, `src/BlueSCSI_config.h`, `src/BlueSCSI.cpp`, `src/BlueSCSI_disk.cpp` |
| [Zephyr m68k RFC](https://github.com/dmvo/zephyr) (zephyr#114672) | tag `m68k-rfc-tested-v5` | Apache-2.0. The arch this port builds on. | `arch/m68k/`, `include/zephyr/arch/m68k/linker.ld`, `soc/qemu/virt_m68k/`, `boards/qemu/m68k/` |
| [nugget-linux](https://github.com/ActionRetro/nugget-linux) | v0.6 | GPL-2. Read for facts only; no code was copied. | the kernel patch and the boot loader |
| Datasheets: NCR 5380, Rockwell R6522, Zilog Z8530 | none | Register semantics; a value that no code source confirms is marked not verified. | |
| *Guide to the Macintosh Family Hardware*, 2nd edition; *Inside Macintosh* volumes II, III and V | none | Cited where `mac_rom` or MAME quote them. | |
