---
title: "Module and drivers"
description: "The mac-classic Zephyr module: its boards, SoC, devicetree, drivers and features, the APIs it offers to applications, and its licence and provenance."
---

# mac-classic: the Zephyr module for the compact Macintosh

`mac-classic` is the Zephyr module of this repository, in
[`modules/mac-classic/`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/modules/mac-classic)
(`zephyr/module.yml` in the repository root points there). It holds the
boards, the SoC, the devicetree, the drivers, the features and the ZBoot
loader. This page lists its parts and the APIs it offers to applications.
What goes where, and why, is in [Repository layout](layout.md); the
hardware is described in the [Hardware reference](hardware-reference.md).

## Parts

The following table lists the directories of the module, relative to
`modules/mac-classic/`, and the page for each.

| Directory | Content | Page |
|---|---|---|
| `boards/apple/mac_classic/`, `boards/apple/mac_se/` | the boards `mac_classic` (the real Mac) and `mac_se` (Snow) | [Hardware reference](hardware-reference.md) |
| `soc/apple/mac68k/` | the SoC `mac68k_se`, linker assertions, reboot | [Design](design.md#board-and-soc) |
| `dts/m68k/apple/mac68k_se.dtsi`, `dts/bindings/` | the shared devicetree and the bindings | [Design](design.md#devicetree) |
| `drivers/interrupt_controller/` | the VIA as a second-level interrupt controller | [Design](design.md#interrupts) |
| `drivers/timer/` | system tick from VIA Timer 1 (120 Hz), cycle counter from Timer 2 | [Design](design.md#system-timer) |
| `drivers/console/` | `mactext`, the text console of 85 × 34 characters | [Design](design.md#text-console) |
| `drivers/serial/` | the polled SCC serial port | [Design](design.md#serial-port) |
| `drivers/adb/`, `drivers/input/` | ADB transceiver, keyboard and mouse | [ADB](adb.md) |
| `drivers/scsi/` | NCR 5380 host and the `scsi` command | [SCSI and DaynaPORT](scsi-net.md) |
| `drivers/ethernet/` | DaynaPORT driver and the `dayna` command | [SCSI and DaynaPORT](scsi-net.md) |
| `drivers/flash/` | the SCSI boot disk as a flash device | [OTA updates](ota.md) |
| `drivers/disk/`, `lib/floppy/` | floppy driver, the `floppy` command, disk formats, read-only HFS | [Floppy disks](floppy.md) |
| `drivers/entropy/` | entropy pool from timing jitter | [Design](design.md#entropy-from-timing-jitter) |
| `subsys/shell/` | the shell on the Mac screen, `mac info`, `reboot`, `macos`, `textbench` | [Shell commands](shell-commands.md) |
| `subsys/banner/` | the boot banner with the Zephyr kite | [Configuration](configuration.md#shell-and-boot-banner) |
| `subsys/netcfg/` | static IPv4 at boot, `netcfg dns` | [Network](network.md) |
| `subsys/maccon/` | the opencode terminal | [opencode terminal](maccon.md) |
| `subsys/web/` | `zweb` | [Web browser](zweb.md) |
| `subsys/games/pong/`, `subsys/games/snake/`, `subsys/games/blocks/` | the games | [zpong](zpong.md), [zsnake](zsnake.md), [zblocks](zblocks.md) |
| `subsys/demo/` | `zdemo` | [40C3 demo](zdemo.md) |
| `subsys/ota/` | MCUmgr OTA on the ZBoot disk | [OTA updates](ota.md) |
| `loader/` | ZBoot, `mkdisk.py`, `zboot.cmake` | [Boot and ZBoot](boot.md) |
| `include/mac/`, `include/maccon/`, `include/zephyr/` | public headers | [APIs for applications](#apis-for-applications) |
| `emul/` | the fake VIA header for the ADB tests | [ADB](adb.md#tests) |
| `scripts/` | `bdf2c.py` (font), `svg2bitmap.py` (boot logo) | none |

## APIs for applications

The following table lists the headers that an application or a new feature
uses.

| Header | Functions | Purpose |
|---|---|---|
| `<mac/mactext.h>` | `mt_putc()`, `mt_write()`, `mt_puts()` | text output with a subset of ANSI escape sequences |
| `<mac/mactext.h>` | `mt_put_cell()`, `mt_put_str()`, `mt_put_run()`, `mt_get_cell()` | text at a position, with an attribute |
| `<mac/mactext.h>` | `mt_clear()`, `mt_clear_rows()`, `mt_clear_eol()`, `mt_set_row_attr()`, `mt_scroll()`, `mt_set_region()` | clearing, scrolling, scroll region |
| `<mac/mactext.h>` | `mt_goto()`, `mt_get_cursor()`, `mt_cursor_show()`, `mt_set_attr()`, `mt_bell()` | cursor, attribute, visual bell |
| `<mac/mactext.h>` | `mt_draw_hline()`, `mt_draw_bitmap()`, `mt_flush()` | pixel rule, bitmap, draw pending output |
| `<mac/mactext.h>` | `mt_console_attach()` | detach `printk()` from the screen for a full-screen program |
| `<mac/shell_mac.h>` | `shell_mac_suspend()`, `shell_backend_mac_get_ptr()` | take the screen and the keyboard from the shell and give them back |
| `<maccon/maccon.h>` | `maccon_kbd_redirect()` | typed text with modifiers and auto-repeat |
| `<mac/bootinfo.h>` | `mac_bootinfo()` | ROM version, SCSI ID and RAM size as ZBoot saw them |
| `<mac/via.h>` | `mac_via_read()`, `mac_via_write()`, `mac_via_update()`, `mac_via_ack()` | VIA registers and bit names |
| `<mac/scsi.h>`, `<mac/daynaport.h>` | [SCSI and DaynaPORT](scsi-net.md#api) | SCSI commands, DaynaPORT status and WiFi |
| `<zephyr/drivers/adb.h>`, `<zephyr/input/input_adb.h>` | [ADB](adb.md#api) | ADB bus, keymap |

The pattern for a full-screen program is in
[Adding a full-screen program](development.md#adding-a-full-screen-program).

The interrupt sources of the VIA are second-level interrupts. A devicetree
node names one with `interrupt-parent = <&via>;` and
`interrupts = <n>;`, where n is the bit in the interrupt flag register
(0 CA2, 1 CA1, 2 shift register, 3 CB2, 4 CB1, 5 Timer 2, 6 Timer 1). The
driver then uses `IRQ_CONNECT(DT_IRQN(node), ...)` and `irq_enable()`.

!!! warning "VIA interrupts"

    An interrupt handler must clear its own flag. Timer 1 and Timer 2
    belong to the system timer.

## Licence and provenance

The module is licensed under Apache-2.0 (see
[LICENSE](https://github.com/benjaminSchilling33/zephyntosh/blob/main/LICENSE)
and
[NOTICE](https://github.com/benjaminSchilling33/zephyntosh/blob/main/NOTICE)
in the repository root). The font comes from the public-domain X11
misc-fixed 6x10 BDF. Hardware facts come from the MIT-licensed `mac_rom`
reverse-engineered ROM source and the other sources in
[References](hardware-reference.md#references); the code comments cite them
with file and line. nugget-linux (GPL-2) was read for facts only; no code
was copied.
