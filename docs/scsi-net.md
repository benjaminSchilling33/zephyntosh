---
title: "SCSI and DaynaPORT"
description: "The NCR 5380 SCSI host driver and the DaynaPORT Ethernet driver for the BlueSCSI v2 WiFi: use, configuration, protocol, API, transfer mode, tests and limits."
---

# SCSI and DaynaPORT: the NCR 5380 host and the Ethernet driver

The Mac reaches the network through the
[BlueSCSI](glossary.md#bluescsi) v2 WiFi, which presents a
[DaynaPORT](glossary.md#daynaport) SCSI/Link Ethernet adapter on a SCSI ID.
Two drivers of the [mac-classic module](module.md) turn it into a normal
Zephyr Ethernet interface: a polled SCSI host driver for the NCR 5380 with a
minimal SCSI initiator API, and the DaynaPORT driver on top of it. This page
is the reference for both. The SD card setup is in
[Hardware setup](hardware.md#sd-card); addresses and WiFi are in
[Network](network.md).

**Status:** <span class="status-hw">real Mac</span> Programmed I/O, the
DaynaPORT driver with firmware v2026.08.17, ping, MCUmgr and `opencode`.
<span class="status-emu">emulator</span> Pseudo-DMA (it fails on the real
Mac), the `scsi bench` figures, DHCPv4.

## Use

You need a running Zephyr shell ([First boot](first-boot.md)).

1. Check the driver and the frame counters:

    ```console
    mac:~$ dayna status
    ```

2. Check the WiFi association and the IPv4 settings:

    ```console
    mac:~$ dayna wifi
    ```

3. List the devices on the SCSI bus:

    ```console
    mac:~$ scsi scan
    ```

You should see `present 1 enabled 1 carrier 1` in the first line of
`dayna status`, the SSID in `dayna wifi`, and one line per SCSI ID in
`scsi scan`, with `Dayna SCSI/Link` on ID 4. What to do when a line differs
is in [Network: troubleshooting](network.md#troubleshooting).

All arguments: [`dayna`](shell-commands.md#dayna),
[`scsi`](shell-commands.md#scsi).

## Configuration

### Kconfig options

The following table lists the options of the SCSI host layer and the 5380
driver (`drivers/scsi/Kconfig`).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_SCSI` | n | the SCSI host layer |
| `CONFIG_SCSI_NCR5380` | y with an enabled `ncr,5380` node | the 5380 driver |
| `CONFIG_SCSI_NCR5380_PDMA` | n | pseudo-DMA with DRQ polling for data phases; keep it off on the real Mac ([Transfer mode on the real Mac](#transfer-mode-on-the-real-mac)) |
| `CONFIG_SCSI_NCR5380_FAST_PIO` | y | the fast software handshake loop; n selects the reference loop |
| `CONFIG_SCSI_NCR5380_PDMA_BLIND` | n | experimental: no DRQ polling after the first byte. Needs `CONFIG_SCSI_NCR5380_PDMA`. |
| `CONFIG_SCSI_NCR5380_SPIN_US` | 2000 | busy-wait budget before a long wait starts to sleep |
| `CONFIG_SCSI_NCR5380_PHASE_TIMEOUT_MS` | 2000 | timeout per phase and per byte |
| `CONFIG_SCSI_NCR5380_BUS_FREE_TIMEOUT_MS` | 1000 | wait for a free bus before arbitration |
| `CONFIG_SCSI_NCR5380_IO_HOOKS` | n | tests only: route the register accesses to the software model |
| `CONFIG_SCSI_INIT_PRIORITY` | 55 | must be lower than `CONFIG_ETH_INIT_PRIORITY` (60) |
| `CONFIG_SCSI_SHELL` | y with `CONFIG_SHELL` | the `scsi` command |

The following table lists the options of the DaynaPORT driver
(`drivers/ethernet/Kconfig`).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_ETH_DAYNAPORT` | y with an enabled `dayna,scsi-link` node, `CONFIG_SCSI` and `CONFIG_NET_L2_ETHERNET` | the driver |
| `CONFIG_ETH_DAYNAPORT_MULTI_PACKET` | y | READ with `cdb[5]` = `0xC0` (several packets) or `0x80` (one packet) |
| `CONFIG_ETH_DAYNAPORT_READ_ALLOC` | 3072 (1524 without multi-packet) | allocation length of a READ; it limits additional packets only |
| `CONFIG_ETH_DAYNAPORT_READS_PER_ROUND` | 4 | READs in a row while packets keep arriving |
| `CONFIG_ETH_DAYNAPORT_RX_STACK_SIZE` | 2048 | the whole IP and TCP receive path runs on this stack; use at least 3072 with TCP and logging (the application does) |
| `CONFIG_ETH_DAYNAPORT_RX_PRIO` | 7 | priority of the receive thread (preemptible) |
| `CONFIG_ETH_DAYNAPORT_RX_BLIND` | n | blind pseudo-DMA for frame bodies; needs `CONFIG_SCSI_NCR5380_PDMA_BLIND` |
| `CONFIG_ETH_DAYNAPORT_CHECK_CRC` | n (`release.conf`: y) | verify the CRC32 appended to each frame; costs CPU time |
| `CONFIG_ETH_DAYNAPORT_WIFI_CARRIER` | y | derive the carrier from WiFi INFO |
| `CONFIG_ETH_DAYNAPORT_WIFI_POLL_MS` | 5000 | interval of the WiFi INFO poll |
| `CONFIG_ETH_DAYNAPORT_REPROBE_MS` | 5000 | retry interval while the device is absent |
| `CONFIG_ETH_DAYNAPORT_SHELL` | y with `CONFIG_SHELL` | the `dayna` command |

### Devicetree

The following table lists the properties of the `ncr,5380` binding (bus
`scsi`). The defaults match the wiring of the SE and the Classic
([Hardware reference](hardware-reference.md#ncr-5380)).

| Property | Default | Meaning |
|---|---|---|
| `reg`, `reg-names` | required | the register block (`"regs"`) and, for pseudo-DMA, the DACK window (`"dack"`) |
| `reg-shift` | 4 | registers are `0x10` apart |
| `write-offset` | 1 | writes go to the odd byte |
| `dack-read-offset` | `0x60` | DACK read address in the DACK window |
| `dack-write-offset` | `0x01` | DACK write address in the DACK window |
| `host-id` | 7 | SCSI ID of the Mac |
| `selection-timeout-ms` | 250 | wait for a target to answer the selection |
| `reset-recovery-ms` | 250 | pause after a bus reset |
| `interrupts` | none | accepted but unused: the driver polls |

The following table lists the properties of the `dayna,scsi-link` binding
(a child of the SCSI node; it includes `ethernet-controller.yaml`).

| Property | Default | Meaning |
|---|---|---|
| `reg` | required | the SCSI ID, or `0xff` to probe IDs 6 to 0 with INQUIRY |
| `local-mac-address` | none | fallback only; the MAC address of the device wins |
| `poll-active-ms` | 8 | receive poll interval while traffic flows (one tick) |
| `poll-idle-ms` | 50 | receive poll interval after 5 s without traffic |
| `skip-ids` | 0 | bitmap of SCSI IDs that a probe never touches |

`dts/m68k/apple/mac68k_se.dtsi` defines the node `scsi: scsi@580000` with
the child `dayna: ethernet@4`; both boards enable them:

```devicetree
&scsi {                       /* scsi@580000 in mac68k_se.dtsi */
	status = "okay";
	host-id = <7>;

	dayna: ethernet@4 {
		compatible = "dayna,scsi-link";
		reg = <4>;            /* BlueSCSI NE4.hda; <0xff> = probe */
		poll-active-ms = <8>;
		poll-idle-ms = <50>;
	};
};
```

Use a fixed `reg` or `skip-ids`, so that a probe never selects the IDs of
the Mac OS disks.

### Network stack

The settings of the application are in the blocks "SCSI + DaynaPORT" and
"network stack" of `app/zephyr-mac/boards/mac_classic.conf` and
`mac_se.conf` ([Configuration](configuration.md)). The core of them:

```cfg
CONFIG_SCSI=y
CONFIG_SCSI_NCR5380_PDMA=n
CONFIG_ETH_DAYNAPORT=y
CONFIG_ETH_DAYNAPORT_RX_STACK_SIZE=3072

CONFIG_NETWORKING=y
CONFIG_NET_L2_ETHERNET=y
CONFIG_NET_IPV4=y
CONFIG_NET_IPV6=n
CONFIG_NET_TCP=y
CONFIG_NET_UDP=y
CONFIG_NET_DHCPV4=y
CONFIG_NET_SOCKETS=y
CONFIG_DNS_RESOLVER=y
CONFIG_NET_TC_RX_COUNT=0
CONFIG_NET_TC_TX_COUNT=0
CONFIG_NET_BUF_FIXED_DATA_SIZE=y
CONFIG_NET_BUF_DATA_SIZE=1536
CONFIG_NET_PKT_RX_COUNT=32
CONFIG_NET_PKT_TX_COUNT=16
CONFIG_NET_BUF_RX_COUNT=40
CONFIG_NET_BUF_TX_COUNT=24
CONFIG_NET_TCP_MAX_RECV_WINDOW_SIZE=8192
CONFIG_NET_TCP_MAX_SEND_WINDOW_SIZE=4096
```

* `CONFIG_NET_TC_RX_COUNT=0` and `CONFIG_NET_TC_TX_COUNT=0`: received
  frames are processed on the receive thread of the driver, sent frames in
  the caller's thread.
* `CONFIG_NET_BUF_DATA_SIZE=1536`: one frame is one buffer.
* `CONFIG_NET_PKT_RX_COUNT=32`: a multi-packet READ can deliver 24 packets.
* The network buffers are the biggest RAM users (40 × 1536 for receive and
  24 × 1536 for send, about 98 KB). RAM is plentiful: raise the counts
  before tuning anything else.
* Random numbers (TCP sequence numbers, DHCP transaction IDs) come from the
  timing-jitter entropy driver of the boards (`CONFIG_ENTROPY_MAC_JITTER`).

The sample `samples/net_dayna` is the same configuration without the rest
of the application and with DHCPv4. Built for `mac_classic` it takes
324 KB of text, 1.7 KB of data and 225 KB of BSS: 550 KB of the 4032 KB of
RAM (13.6 %), including the network shell and logging.

## Protocol

The source for the protocol is the BlueSCSI v2 firmware, tag `v2026.08.17`
(commit `4d0f96fe`), files `lib/SCSI2SD/src/firmware/network.c` and
`network.h` (ISC licence). The `network.c:N` citations on this page refer
to that tag. The code was read, not run, and none of it was copied.

The BlueSCSI turns a SCSI ID into the network device when the SD card holds
an image named `NE<id>` (for example an empty `NE4.hda`;
`src/BlueSCSI.cpp:564, 650`). The WiFi credentials come from the keys
`WiFiSSID`, `WiFiPassword` and `WiFiMACAddress` in the `[SCSI]` section of
`bluescsi.ini` (`src/BlueSCSI_disk.cpp:1692-1720`).

### Commands

The following table lists the SCSI commands that the driver sends.

| Command | CDB | Data | BlueSCSI behaviour | Use in the driver |
|---|---|---|---|---|
| INQUIRY | `12 00 00 00 24 00` | in | vendor `Dayna`, product `SCSI/Link`, revision `2.0f`, type `0x03`, byte 2 = `0x01` (`src/BlueSCSI_config.h:110,133`, `inquiry.c:223-226, 339-342`) | matches the vendor prefix `Dayna` and the product prefix `SCSI/Link` |
| `0x09` | `09 00 00 00 12 00` | in, 18 bytes | MAC address (6 bytes) and three counters that are always zero; the length is fixed (`network.c:338-347`) | MAC address; fallbacks are `local-mac-address`, then a random locally administered address |
| `0x0E` | `0E 00 00 00 00 80` | none | `cdb[5] & 0x80` enables the interface and flushes the receive queue; otherwise it disables (`network.c:426-439`) | at probe and after every SCSI bus reset |
| `0x0D` | `0D 00 00 00 06 00` | out, 6 bytes | adds a multicast address; there is no command to remove one (`network.c:409-424`) | `ethernet_api.set_config()` with a filter |
| `0x08` READ | `08 00 00 0C 00 C0` | in | see [READ](#read) (`network.c:224-336`) | receive thread |
| `0x0A` WRITE | `0A 00 00 LL LL 80` | out | see [WRITE](#write) (`network.c:349-402`) | one frame per command |
| `0x1C` | `1C <sub> 00 LL LL 00` | varies | WiFi vendor commands (`network.c:91-212, 455-476`, `network.h:43-68`) | `dayna_wifi_*()` |

### READ

`cdb[3..4]` is the allocation length. The device does not truncate to it
(`network.c:224-336`):

* A length of 1 gives CHECK CONDITION (`:234-239`).
* With an empty queue the device sends one 6-byte header of zeros and then
  the status (`:241-260`).
* Otherwise it sends, per packet, a 6-byte header
  `[len_hi, len_lo, 0, 0, 0, flags]`, pauses 75 µs (`:316`) and sends `len`
  bytes. `len` covers the frame, padded with zeros to at least 60 bytes,
  plus a trailing CRC32 of 4 bytes in little-endian order (`:495-507`). The
  first packet is always sent in full, whatever the allocation length.
* Another packet follows only if all of the following hold: `cdb[5]` has
  bit 6 set (`:227-232, 281-286`), the queue is not empty,
  `total + 1524 + 6 <= length` (`:288-292`) and `total < 2 × 1530`
  (`:294-298`). `flags = 0x10` marks that another packet follows (`:305`).
  There is a gap of 300 µs between packets (`:329`).

With the default allocation length of 3072 a READ returns at most 2
full-size frames, or up to 23 minimum-size frames (70 bytes each on the
bus). The Dayna driver for Mac OS sends `05 F4 C0` (length 1524) and
therefore gets one packet per READ.

The receive queue of the device holds 20 frames; it drops frames on
overflow and while the interface is disabled.

### WRITE

With `cdb[5] == 0` the data is one frame of `cdb[3..4]` bytes. Otherwise
the data is framed: a 4-byte header `{len_hi, len_lo, 0, 0}` and `len`
bytes, repeated until a header with length 0. The device clamps `len` to
1520. The driver uses the framed form with one frame per command, padded
to 60 bytes.

### WiFi vendor commands

The following table lists the sub-commands of opcode `0x1C` (in `cdb[1]`).

| Sub-command | Name | Data | Notes |
|---|---|---|---|
| 1 | SCAN | in, 1 byte | 1 = scan started, otherwise a negative `int8` (`network.c:91-98`) |
| 2 | COMPLETE | in, 1 byte | 1 = scan finished (`:100-106`) |
| 3 | SCAN_RESULTS | in, at least 2 bytes | a 16-bit big-endian byte count and up to 10 entries of 74 bytes; CHECK CONDITION before the scan has finished (`:108-164`) |
| 4 | INFO | in | the count 74 and one entry for the current network; the SSID is empty when not associated (`:166-189`) |
| 5 | JOIN | out, 130 bytes | `cdb[3..4]` must be 130; `{ssid[64], key[64], channel, pad}`; the join is asynchronous, the status is GOOD (`:191-212`) |

An entry is the packed structure
`{ssid[64], bssid[6], int8 rssi, u8 channel, u8 flags, pad}`; bit 0 of
`flags` means that the network needs a key. The driver encodes and decodes
these structures byte by byte (`daynaport_proto.c`), so alignment and byte
order of the CPU do not matter.

### Snow

Snow has its own DaynaPORT model, which differs in three points: it sends
up to 8 packets per READ, bounded by the allocation length; it pads frames
to 64 bytes before the CRC; and it rejects the WiFi commands.

## API

### SCSI host

The following functions are declared in
[`include/mac/scsi.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/mac/scsi.h).

| Function | Purpose |
|---|---|
| `scsi_transfer(host, &xfer)` | runs one command: arbitration, selection without ATN, COMMAND, data, STATUS, MESSAGE IN. It takes the bus lock. Data goes to `xfer.buf` and `xfer.len`, or through a `data_phase` callback for data that describes its own length. |
| `scsi_wait_phase()`, `scsi_data_in()`, `scsi_data_out()` | primitives for the callback. A `NULL` buffer discards or sends zeros. The mode is `PIO`, `PDMA`, `BLIND` or `AUTO`. |
| `scsi_simple_cmd()`, `scsi_inquiry()`, `scsi_request_sense()`, `scsi_test_unit_ready()` | helpers for common commands |
| `scsi_bus_reset()` | resets the bus |
| `scsi_lock()`, `scsi_unlock()` | recursive bus lock for sequences of commands |
| `scsi_host_get_stats()` | the counters that `scsi stats` prints |

The following table lists the error codes.

| Error | Meaning |
|---|---|
| `-ENODEV` | selection timeout: no device on this ID |
| `-EBUSY` | arbitration lost |
| `-ETIMEDOUT`, `-EIO` | the transfer failed and the bus was reset; the counter `bus_resets` is incremented |
| `status == 0x02` | CHECK CONDITION. `scsi_simple_cmd()` reads the sense data and returns `-EIO`. |

### DaynaPORT

The device is a normal Zephyr Ethernet interface
(`net_if_lookup_by_dev()`). The following additional functions are declared
in
[`include/mac/daynaport.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/mac/daynaport.h).
They take the SCSI bus lock and can be called from any thread, not from an
interrupt handler.

| Function | Purpose |
|---|---|
| `dayna_get_status(dev, &st)` | present, enabled and carrier state, SCSI ID, MAC address, revision, counters |
| `dayna_read_mac()`, `dayna_set_enabled()`, `dayna_add_multicast()` | the commands `0x09`, `0x0E` and `0x0D` |
| `dayna_wifi_info(dev, &net)` | SSID, BSSID, signal and channel of the current network |
| `dayna_wifi_scan(dev, nets, max, timeout)` | SCAN, a poll of COMPLETE every 100 ms, then SCAN_RESULTS. The three steps also exist as `dayna_wifi_scan_start()`, `_complete()` and `_results()`. |
| `dayna_wifi_join(dev, ssid, key, channel)` | JOIN; asynchronous, poll `dayna_wifi_info()` for the result |

## How it works

### Transfer on the 5380

The driver is a polled initiator. A command goes through these phases, as
in the SE ROM (`mac_rom` `se/os/scsi_mgr.s`):

* **Bus free and arbitration.** The driver waits for BSY and SEL to be
  released, puts its ID on the bus and sets the arbitration bit of the
  mode register. If the chip reports a lost arbitration, it retries.
* **Selection.** The driver asserts SEL with its own ID and the target ID,
  without ATN (no disconnect), and waits `selection-timeout-ms` for the
  target to assert BSY.
* **Phases.** For every REQ the driver reads the phase from the bus status
  register, writes it to the target command register and moves bytes:
  COMMAND, DATA IN or DATA OUT, STATUS, MESSAGE IN.
* **Errors.** A wrong phase or a timeout ends the transfer. If the bus
  stays busy, the driver resets it and counts the reset; the DaynaPORT
  driver then enables its device again. After CHECK CONDITION the helper
  reads the sense data.

All SCSI work runs in thread context under one mutex per host, with
interrupts enabled: the tick and ADB keep running. The 5380 has no FIFO and
the target waits for each handshake, so an interrupt only slows a transfer.
VIA PB6 stays 1, which masks the interrupt of the 5380.

The SCSI bus is not reset at boot. ZBoot clears the registers of the chip
and the driver only quiesces it, so the BlueSCSI keeps its WiFi
association.

### Transfer mode on the real Mac

!!! warning "Pseudo-DMA is off on purpose"

    The application uses programmed I/O only (`CONFIG_SCSI_NCR5380_PDMA=n`
    in `app/zephyr-mac/boards/mac_classic.conf` and `mac_se.conf`). With
    pseudo-DMA the Macintosh Classic with a BlueSCSI v2 left data-phase
    handshakes unfinished (`finishRead` and `stopWrite` timeouts in the
    `log.txt` of the BlueSCSI) and the DaynaPORT stopped delivering frames.
    Snow never showed this. With programmed I/O, ping, MCUmgr and
    `opencode` work on the real Mac.

The driver has three ways to move data bytes:

* **Programmed I/O** ([PIO](glossary.md#pio-and-pseudo-dma)): the driver
  does the REQ and ACK handshake for every byte. This is the default.
* **Pseudo-DMA with DRQ polling** (`CONFIG_SCSI_NCR5380_PDMA`): the chip
  does the handshake; the driver waits for DRQ and reads or writes the
  DACK address. The last byte of each phase still goes through programmed
  I/O, which fixed a lost handshake seen on the real Mac.
* **Blind pseudo-DMA** (`CONFIG_SCSI_NCR5380_PDMA_BLIND`, experimental):
  no DRQ polling after the first byte. The glue logic of the Mac stalls
  the CPU until the target is ready and raises a bus error when that takes
  too long ([Hardware reference](hardware-reference.md#ncr-5380)), so this
  mode needs bus-error recovery, which the driver does not have.

The fast loop for programmed I/O (`CONFIG_SCSI_NCR5380_FAST_PIO`) does the
same register accesses per byte as the reference loop, with precomputed
addresses and an inline poll of 64 reads of the bus status register before
it falls back to the timed waits. Timeouts are therefore never shorter. The
following table shows `scsi bench` in Snow.

| Direction | Reference loop | Fast loop |
|---|---|---|
| read | 2837 B/s | 13 577 B/s |
| write | 2672 B/s | 12 752 B/s |

### The Ethernet driver

* **Probe.** At init (`CONFIG_ETH_INIT_PRIORITY`, after the SCSI host) the
  driver sends INQUIRY to the ID in `reg`, or to IDs 6 to 0 when `reg` is
  `0xff`, skipping the host ID and `skip-ids`. Then it reads the MAC
  address and enables the interface. If nothing answers, the receive
  thread probes again every `CONFIG_ETH_DAYNAPORT_REPROBE_MS` and updates
  the link address when the device appears.
* **Receive.** The thread `dayna_rx` sends up to
  `CONFIG_ETH_DAYNAPORT_READS_PER_ROUND` READs in a row while packets
  arrive. It keeps reading headers while the target stays in DATA IN and
  does not trust the `0x10` flag, because Snow behaves differently. It
  accepts lengths from 18 to 1524, receives the frame straight into the
  `net_pkt` buffer, reads the 4 CRC bytes separately and drops them; with
  `CONFIG_ETH_DAYNAPORT_CHECK_CRC` it checks them first. Packets are
  handed to the stack only after the SCSI command has ended, because with
  `CONFIG_NET_TC_RX_COUNT=0` the stack can send from inside
  `net_recv_data()`.
* **Send.** A frame is sent in the caller's thread as one framed WRITE.
  The padding to 60 bytes and the terminating zero header always use
  programmed I/O. A send wakes the receive thread.
* **Carrier.** The carrier is on while the device is enabled and WiFi INFO
  reports an SSID, polled every `CONFIG_ETH_DAYNAPORT_WIFI_POLL_MS` while
  idle. After three failed WiFi commands the driver treats WiFi as absent,
  and the carrier follows the enable state
  ([Design](design.md#wifi-commands-are-optional)).
* **Recovery.** When the bus reset counter changes, the driver sends the
  enable command again. After 3 transport errors in a row it marks the
  device absent and probes again.
* **Statistics.** `ethernet_api.get_stats()` (with
  `CONFIG_NET_STATISTICS_ETHERNET`) and the counters that `dayna status`
  prints: reads, empty reads, multi-packet reads, the maximum per read,
  dropped packets, frame and CRC errors, re-enables.

The following table shows how long the receive thread waits before the next
READ. Polling an idle device costs CPU time, so the interval grows with the
time since the last frame.

| Condition | Next READ |
|---|---|
| frames were just received | at once |
| a frame was sent and no reply has arrived | 2 ms, up to 8 times |
| traffic within the last 500 ms | `poll-active-ms` (8 ms) |
| idle for less than 5 s | 25 ms |
| idle for 5 s or more | `poll-idle-ms` (50 ms) |

The size of the per-READ packet queue follows from the rules in
[READ](#read): `(length - 1530) / 70 + 2` entries, at least 8 for Snow.

## Tests

All driver tests use a software model of the 5380 as wired in the Mac
(`CONFIG_SCSI_NCR5380_IO_HOOKS`, `tests/common/fake/`). The model checks
the address decoding (even and odd bytes, the DACK addresses), bus
conflicts, undriven latches and DACK accesses without DRQ, which are a bus
error on the real glue logic. Every suite asserts that these counters stay
zero. The following table lists the suites.

| Suite | Scenarios | Covers |
|---|---|---|
| `tests/drivers/scsi_ncr5380` | `pio`, `pdma`, `blind` | INQUIRY, selection timeout, CHECK CONDITION with sense, overrun and underrun, READ in all transfer modes, unexpected bus free, REQ timeout with bus reset, lost arbitration, stuck BSY, wrong phases, the data-phase callback |
| `tests/drivers/eth_daynaport` | `pio`, `pdma`, `blind`, `single_packet` | probe, MAC address, enable, carrier, single and multi-packet READ, 19 small frames in one READ, 3 full-size frames, padding, CRC check, bad length, framed WRITE, multicast, WiFi info, scan and join, re-enable after a bus reset, firmware without WiFi commands |
| `tests/net/daynaport_e2e` | default, `pdma`, `single_packet` | Zephyr's IPv4 stack end to end against a fake peer: a DHCPv4 lease, 100 pings to the gateway, 10 pings of 1514 bytes, UDP echo from 1 to 1472 bytes through BSD sockets, a burst of 16 datagrams from one READ |

The DaynaPORT model (`tests/common/fake/fake_dayna.c`) implements the
behaviour described in [Protocol](#protocol): the queue of 20 frames,
padding, CRC, the multi-packet rules, the pauses (as bus stall ticks),
framed and single WRITE, the WiFi commands and the disable on a bus reset.

To run the suites (environment:
[Development environment](development.md#environment); all tests:
[Testing](testing.md)):

```shell
west twister -T tests/drivers/scsi_ncr5380 -T tests/drivers/eth_daynaport -T tests/net \
    -p native_sim -p qemu_m68k/qemu_virt_m68k_m68000
```

Twister skips suites with the tag `net` on `qemu_virt_m68k_m68000`. Run the
network suite there directly:

```shell
west build -p -b qemu_m68k/qemu_virt_m68k_m68000 -d build/scsi-m68k-e2e tests/net/daynaport_e2e
west build -d build/scsi-m68k-e2e -t run
```

The `pio` scenarios also run with `CONFIG_SCSI_NCR5380_FAST_PIO=n` (the
`pio_ref` variants). The results recorded when the drivers were written:
166 of 166 test cases on native_sim; on the QEMU 68000 (big-endian, strict
alignment) 60 of 60 for `scsi_ncr5380`, 22 of 22 for `eth_daynaport` and 6
of 6 for `daynaport_e2e`. The drivers also run in every end-to-end test in
Snow and on the real Mac
([Status on the real Mac](hardware.md#status-on-the-real-mac)).

## Limits

* Pseudo-DMA fails on the real Mac as described above. Whether another
  handshake timing would make it work has not been investigated.
* Blind pseudo-DMA needs the bus-error recovery points of
  [Zephyr patch 2](patches.md#patches), which the driver does not use.
  Keep `CONFIG_SCSI_NCR5380_PDMA_BLIND` off on the real Mac; the model
  only checks the logic.
* The transfer rates are measured in Snow. On the real Mac the only
  figure is the OTA upload ([OTA updates](ota.md)).
* The BlueSCSI has no command to remove a multicast address: filters
  accumulate until the next enable.
* A WiFi JOIN is probably not saved to the SD card (the firmware calls
  `platform_network_wifi_join()` with `false`); this is not verified.
  `bluescsi.ini` is the persistent way.
* The counters of command `0x09` are always zero; the driver ignores them.
* The BSSID in WiFi INFO can be zero while connected; the driver does not
  use it for the carrier.
* `skip-ids` is set in the devicetree only. The bitmap of Mac OS disks
  that ZBoot passes in the boot-info block is not used for it.
