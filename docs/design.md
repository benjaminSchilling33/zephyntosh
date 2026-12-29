---
title: "Design"
description: "Why Zephyntosh is built the way it is: goals and non-goals, the key decisions with their reasons and the rejected alternatives, and how Zephyr is integrated on the compact Macintosh."
---

# Design

This page explains why Zephyntosh is built the way it is: the goals, the
decisions that shape the port, and how Zephyr is integrated on a 68000
Macintosh. It describes the system as built. The facts about the hardware
are in the [Hardware reference](hardware-reference.md); each driver and
feature has its own page.

## Goals and non-goals

The goals:

* Boot Zephyr on a Macintosh Classic with 4 MB of RAM. Zephyr owns the whole
  machine: no ROM or Mac OS code runs after the takeover.
* Use the built-in 512 × 342 screen as a text terminal and the ADB keyboard
  for input.
* Speak TCP/IP over the DaynaPORT emulation of the BlueSCSI v2 WiFi with
  Zephyr's own network stack.
* Make the Mac a usable terminal for opencode sessions that run on a PC.
* Keep the platform code clean, Apache-2.0 and shaped like upstream Zephyr:
  board, SoC, drivers and bindings in one module.

The non-goals:

* Sound, a mouse pointer or a graphical user interface, and a driver for the
  real-time clock or the parameter RAM.
* Running next to Mac OS, or returning to Mac OS without a reboot.
* Booting from a replacement ROM or without a Mac ROM.
* IPv6 and TLS on the Mac: TLS is too slow on a 7.83 MHz 68000, which is
  why [zweb](zweb.md) leaves it to a proxy on the PC.
* The Macintosh Plus and the 128K: they have no ADB, another keyboard and
  the overlay on VIA PA4.

## Key decisions

### The SE in the emulator, the Classic as the target

Development and the automated tests run on an emulated Macintosh SE FDHD
with 4 MB ([Snow](emulator.md)). The real Macintosh Classic is the target.

The ROM of the Classic is not available as source, and a ROM image of it
cannot be distributed. The SE is the direct ancestor of the Classic (MAME
derives its Classic from the SE FDHD), with the same 68000, VIA, SCC,
NCR 5380 and ADB transceiver at the same addresses. The differences that
matter are listed in
[SE and Classic](hardware-reference.md#se-and-classic). What the emulator
cannot show is listed in
[What only the real Mac shows](hardware.md#what-only-the-real-mac-shows).

### Boot from a dedicated SCSI disk

Zephyr boots from its own disk image on the BlueSCSI. The disk has an Apple
partition map and a driver partition that holds [ZBoot](boot.md). The Mac
ROM loads and runs the driver of every SCSI disk during startup, before it
chooses a startup disk, so ZBoot runs without Mac OS and without a change to
the Mac OS disk. A key at the ZBoot prompt returns to the ROM, which then
boots Mac OS as usual.

The following alternatives were considered and rejected.

| Alternative | Why not |
|---|---|
| A Mac OS application that loads Zephyr and takes over | Mac OS has to boot first (about 30 s), the application needs a Mac OS volume, and that volume is never unmounted cleanly. |
| Floppy boot blocks with a second-stage loader | Needs a floppy disk or a floppy emulator, and is slow. |
| Boot blocks on the Mac OS startup volume | Puts the user's System disk at risk. |
| A replacement ROM | The ROM of the Classic is soldered. |
| A system extension (INIT) | The same drawbacks as the application, in a more fragile environment. |

The cost of the chosen way is a dependence on the boot code of the ROM, and
the system heap is small at that point, so the loader has to be small
(ZBoot is about 4 KB).

### Vector table at address 0

Zephyr is linked at physical address 0. The vector table of the m68k arch
becomes the exception table of the 68000, and ZBoot enters Zephyr through
vectors 0 and 1 (initial stack pointer and program counter), like a
hardware reset.

The 68000 has no vector base register: it always fetches vectors from
address 0. The linker script of the arch puts `.m68k_vector_table` at the
start of RAM for images that do not execute in place. A linker assertion in
the SoC (`mac68k_asserts.ld`) fails the build if the table is not at 0.

### Zephyr RAM ends at 0x3F0000

Zephyr's RAM is `0x000000` to `0x3EFFFF`. The top 64 KB are reserved: they
hold the screen and sound buffers that the ROM placed there, the boot-info
block and the trampoline of ZBoot
([memory map](boot.md#memory-map)). A second linker assertion keeps the
image below `0x3F0000`.

### The VIA as a second-level interrupt controller

All seven interrupt sources of the VIA share CPU level 1. The VIA driver is
a second-level interrupt controller (`CONFIG_MULTI_LEVEL_INTERRUPTS`), the
same pattern as the Goldfish PIC of the arch's QEMU board. Drivers name a
VIA source as their interrupt in the devicetree and use `IRQ_CONNECT()` as
usual. No change to the arch is needed for this.

### A 120 Hz tick from VIA Timer 1

The system tick is 120 Hz. The VIA clock is 783 360 Hz, which is
2^10 × 3^2 × 5 × 17: 120 divides it exactly (6528 clocks per tick), 100
does not.

### A dedicated text console

The screen is driven by `mactext`, a text console written for this frame
buffer, not by Zephyr's character frame buffer (CFB) on a display driver.
CFB is generic: it draws per pixel, redraws the whole screen on a flush and
has no scroll primitive, which is too slow on this CPU. The font is the
public-domain X11 6x10 font, which gives 85 × 34 characters; a terminal
needs at least 80 columns, and an 8-pixel font gives only 64.

### An own SCSI layer, with programmed I/O

Zephyr has no SCSI subsystem, so the module has a minimal SCSI initiator
API and a polled driver for the NCR 5380
([SCSI and DaynaPORT](scsi-net.md)). The DaynaPORT never interrupts and
never disconnects, so polling loses nothing.

Data moves by programmed I/O. Pseudo-DMA, where the chip does the
handshake, is implemented and faster in the emulator, but on the real Mac
with a BlueSCSI v2 it left data-phase handshakes unfinished and the
DaynaPORT stopped delivering frames. A programmed I/O loop tuned for speed
replaced it
([Transfer mode on the real Mac](scsi-net.md#transfer-mode-on-the-real-mac)).

### IPv4 without extra network threads

The network stack is IPv4 only, with TCP, UDP, DHCPv4, DNS and BSD sockets.
`CONFIG_NET_TC_RX_COUNT` and `CONFIG_NET_TC_TX_COUNT` are 0: received
frames are processed on the thread of the DaynaPORT driver, sent frames in
the caller's thread. `CONFIG_NET_BUF_DATA_SIZE` is 1536, so one frame fits
in one buffer. Both save CPU time and copies; RAM is plentiful with 4 MB.

The image for the real Mac has a static IPv4 address, so the PC programs
(macterm, zwebproxy, the MCUmgr client) know where the Mac is; the emulator
image uses DHCPv4 from Snow's NAT ([Network](network.md#addresses)).

### The Zephyr shell on the Mac screen

The image boots to the Zephyr shell on the built-in screen (the `shell_mac`
backend: output through `mactext`, input from the ADB keyboard). The
[opencode terminal](maccon.md), the browser, the games and the demo are
shell commands that take over the screen and give it back.

The first version started the terminal directly. The shell replaced that
because the diagnostic commands (`net`, `dayna`, `scsi`, `mac info`,
`kernel`) are needed on the real Mac, where no serial cable is attached.
The terminal can still start by itself after boot
(`CONFIG_MACCON_SHELL_AUTOSTART_S`).

### The input thread above the shell

The input thread runs at priority 2, the main thread and the shell at
priority 5 (`CONFIG_INPUT_THREAD_PRIORITY_OVERRIDE`). With Zephyr's default,
the lowest priority, a busy terminal starved the input thread: the release
of ++"Return"++ arrived late and the terminal repeated the key. For the
same reason the terminal does not auto-repeat ++"Return"++ or Command
chords, and stops a repeat after `CONFIG_MACCON_KBD_REPEAT_MAX_MS`.

### The serial port as a mirror

SCC channel A (the modem port) is a polled Zephyr UART. `printk()` output
goes to the screen and to this port. In Snow the port is captured to a log
file, which is what the tests read; on the real Mac it needs a cable and is
optional.

### Back to Mac OS with a one-shot flag

The `macos` command writes the flag `'MACO'` to `0x3F0FF0`, outside
Zephyr's RAM, and reboots. The warm start of the ROM keeps RAM intact
because Zephyr also sets the `WarmStart` signature, so ZBoot finds the
flag, clears it and returns to the ROM. This gets back to Mac OS without
touching the SD card and without holding a key.

### Entropy from timing jitter

The Mac has no random number generator, and Zephyr's test generator is not
acceptable for a device on a network. The `apple,mac-jitter-entropy` driver
hashes the timing of ADB, keyboard, SCSI and Ethernet events, the time at
boot and the MAC address into a pool. It makes TCP sequence numbers and
DHCP transaction IDs differ between boots and machines; it is not a
cryptographic generator.

### WiFi commands are optional

The BlueSCSI firmware has vendor commands for the WiFi state. The
DaynaPORT driver uses them for the carrier state, but treats WiFi as absent
after three failed commands; the carrier then follows the enable state.
Snow and older firmware reject these commands, and without this rule the
interface would never come up there.

### Updates with MCUmgr on the boot disk

Network updates use Zephyr's stock MCUmgr image management and MCUboot's
`bootutil` library on a flash driver that presents the boot disk as flash.
ZBoot has two image slots and a boot control block for a test boot with
automatic revert ([OTA updates](ota.md#how-it-works)). There is no MCUboot
itself: ZBoot is the boot loader, and Zephyr does the image check before a
switch.

### Arch fixes as west patches

The m68k arch is an unmerged RFC. The fixes it needs on a real 68000 are
kept as patch files in this repository and applied by `west patch`
([Zephyr patches](patches.md)); the SoC stops the build on an unpatched
tree. Earlier workarounds in the module (alignment flags, a linker
snippet) are gone. This keeps the Zephyr tree pinned and the changes in a
form that can be proposed upstream.

### One repository, one module

The repository is the west manifest and a single Zephyr module. One
`west update` and `west patch apply` give a tree that builds, and there is
no version skew between repositories
([Repository layout](layout.md)).

## Zephyr integration

### Board and SoC

The SoC is `soc/apple/mac68k` (family `mac68k`, SoC `mac68k_se`). The name
describes the hardware family, an SE-class compact Mac with ADB. Two boards
use it, `mac_classic` and `mac_se`; they share
`dts/m68k/apple/mac68k_se.dtsi` and differ only in the model name.

The SoC selects `CONFIG_CPU_M68000` and `CONFIG_SOC_PREP_HOOK` and sets the
defaults in the following table.

| Option | Value | Reason |
|---|---|---|
| `CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC` | 783360 | the VIA clock |
| `CONFIG_SYS_CLOCK_TICKS_PER_SEC` | 120 | divides the VIA clock exactly |
| `CONFIG_XIP` | n | the image runs from RAM |
| `CONFIG_TIMEOUT_64BIT` | n | 64-bit tick arithmetic cost about 2 % of the CPU at an idle prompt in Snow; 32 bits cover 207 days at 120 Hz |
| `CONFIG_NUM_IRQS` | 264 | 256 CPU vectors and 8 VIA lines |
| `CONFIG_2ND_LVL_ISR_TBL_OFFSET` | 256 | the VIA lines follow the CPU vectors |
| `CONFIG_2ND_LVL_INTR_00_OFFSET` | 25 | the VIA is on autovector level 1 (vector 25) |
| `CONFIG_MAX_IRQ_PER_AGGREGATOR` | 8 | one VIA |

`soc_prep_hook()` runs before the BSS is cleared. It disables and clears
all VIA interrupts again, keeps sound off and the 5380 interrupt masked,
selects the main screen and sound buffers, and copies the boot-info block
of ZBoot into Zephyr's RAM (`CONFIG_MAC68K_BOOTINFO`), after checking its
magic number, size and checksum.

### Devicetree

The following table lists the bindings of the module (in `dts/bindings/`)
and the driver for each.

| Compatible | Main properties | Driver |
|---|---|---|
| `apple,mac-via` | `reg`, `reg-shift` (9), `clock-frequency`, `#interrupt-cells = <1>` (the cell is the IFR bit, 0 to 6) | `drivers/interrupt_controller/intc_mac_via.c` |
| `apple,mac-via-timer` | `interrupts` (6, Timer 1) | `drivers/timer/mac_via_timer.c` |
| `apple,mac-video` | `reg`, `width`, `height`, `stride` | `drivers/console/mactext.c` |
| `apple,mac-scc`, `apple,mac-scc-channel` | `reg` (read and write base), `clock-frequency`; per channel `reg`, `current-speed` | `drivers/serial/uart_mac_scc.c` |
| `apple,mac-adb`, `apple,adb-keyboard`, `apple,adb-mouse` | [ADB](adb.md#configuration) | `drivers/adb/`, `drivers/input/` |
| `ncr,5380`, `dayna,scsi-link` | [SCSI and DaynaPORT](scsi-net.md#configuration) | `drivers/scsi/`, `drivers/ethernet/` |
| `zom,scsi-disk-flash` | `reg` (SCSI ID), `size`, fixed partitions | `drivers/flash/flash_scsi_disk.c` |
| `apple,mac-swim` | `reg` | `drivers/disk/disk_swim.c` |
| `apple,mac-jitter-entropy` | none | `drivers/entropy/entropy_mac_jitter.c` |

The SCSI node uses the base address `0x580000`. The SE ROM uses
`0x5FF000`; both addresses select the chip.

### Interrupts

The VIA driver connects one handler to CPU vector 25. The handler reads
`IFR & IER`, calls the handler of every pending line, lowest bit first, and
repeats while a line is pending, at most four rounds. The level-1 handler
of the ROM serves one source per interrupt; serving all of them in one
pass saves interrupt entries. Each leaf driver clears its own flag: the
timer by reading the low byte of the Timer 1 counter, the ADB driver by
touching the shift register.

When the VIA and the SCC request at the same time, the CPU sees level 3.
The driver therefore also connects vector 27 and handles it as "VIA, then
level 2".

Each VIA access takes 1 to 2 µs because it is synchronous to the E clock.
`mac_via_read()` and its siblings are forced inline: with `-Os` the
compiler otherwise emits calls that cost more than the access.

### System timer

Timer 1 runs free with the latch 6526: the period is latch + 2 clocks,
6528 clocks or 1/120 s. Its interrupt announces the tick.

The cycle counter is Timer 2, not Timer 1: reading the Timer 1 counter
clears the interrupt flag and would lose a tick. Timer 2 runs free with its
interrupt off, and the driver extends its 16 bits to 64 in software. Timer
2 wraps after 84 ms, so the count is folded in at every tick. Timers 1 and
2 are therefore reserved for the timer driver.

Timer 1 sets one flag however many periods have passed. When interrupts
were locked for longer than a tick (the floppy driver does this while a
sector passes under the head), the handler announces every tick that the
cycle counter says has passed, so kernel time does not fall behind.

The kernel is not tickless. Idle is the `STOP` instruction of the arch; the
next tick wakes it.

### Text console

`mactext` keeps a shadow buffer of characters and attributes and draws in
batches. The renderer and the scrolling are built for the 68000:

* **Table renderer.** A 6-pixel cell repeats its alignment every 8 cells
  (48 pixels, 3 words). For each of the 8 positions there is a table of all
  glyphs, normal and inverse, shifted into place. Eight cells of one scan
  line cost 8 table lookups and 3 word stores in a hand-written loop. The
  tables (about 42 KB) are built at boot. Measured with `textbench` in
  Snow: about 650 CPU cycles per character, against about 2500 for a
  renderer that reads, modifies and writes each cell.
* **Dirty spans.** Output marks a span of columns per row; a flush draws
  each span once and moves the cursor block once. The words at the edges
  are masked, so pixels outside the span (the boot logo, a game) stay.
* **Jump scroll.** A newline on the last row does not move the frame
  buffer. The new line goes to a spare shadow row, and the flush scrolls
  the screen once by all pending lines with `movem.l` copies. The first
  scroll after a quiet period is drawn at once; while output keeps coming,
  the screen scrolls at most every
  `CONFIG_MAC_TEXT_CONSOLE_JUMP_SCROLL_MS`. Lines that scroll past before a
  flush are never drawn.

`printk()` and standard output go to the screen through a hook that chains
to the hook installed before it, the UART console on the SCC. A program
that owns the screen detaches the console with `mt_console_attach(false)`.
The functions are listed in
[APIs for applications](module.md#apis-for-applications).

### Serial port

The SCC driver is polled: `poll_in` and `poll_out` only, with a bounded
wait in `poll_out`, so a missing SCC never blocks `printk()`. Channel A
runs at 9600 baud; channel B is disabled. The driver does not use the SCC
interrupt.

### Reboot and fatal errors

`sys_arch_reboot()` masks interrupts, switches sound off, writes the
`WarmStart` signature `'WLSC'` to `0x0CFC` and jumps to the reset program
counter that the ROM header holds at `0x400004`. Every 68000 Mac ROM has
this entry. The signature makes the ROM skip its RAM test, as a Mac OS
restart does. The ROM then runs ZBoot again. The `RESET` instruction is
never used
([ROM overlay](hardware-reference.md#rom-overlay)).

There is no handler of its own for fatal errors: the dump of the arch goes
through `printk()` to the screen and the serial port. With the
[Zephyr patches](patches.md) it shows the access address for bus and
address errors, the typical crash on a 68000 being a word access to an odd
address.

### Arch requirements

The following table lists what a real 68000 Macintosh needs from the m68k
arch and where it is met.

| Requirement | Why | Where |
|---|---|---|
| Decode the group-0 exception frame of the 68000 | Bus and address errors push 7 words; without decoding, the fatal dump is wrong | [patch 1](patches.md#patches) |
| Recovery points for bus errors | A blind pseudo-DMA transfer ends in a bus error when the target is slow | [patch 2](patches.md#patches); not yet used by the SCSI driver |
| Level 7 interrupt can be connected | The programmer's switch of the SE | [patch 3](patches.md#patches); no handler is connected |
| Long-word aligned boot stack and TLS blocks | An odd stack pointer is an address error on a real 68000 | [patch 4](patches.md#patches) |
| `-mstrict-align` for 68000 code | The compiler must not merge byte stores into misaligned word stores | [patch 5](patches.md#patches) |
| Vector table at address 0 | The 68000 has no vector base register | linker assertion in the SoC |
| Interrupt nesting by priority (optional) | Shorter latency for higher levels | [patch 6](patches.md#patches); off |

The interrupt model with a second-level controller, the system clock API,
the `STOP` idle, thread-local storage and the context switch of the arch
are used as they are.
