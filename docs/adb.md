---
title: "ADB"
description: "The ADB host driver for the transceiver of the Macintosh SE and Classic, the keyboard and mouse input drivers and the keymap helper: use, configuration, protocol, API, tests and limits."
---

# ADB: the bus driver, keyboard and mouse

[ADB](glossary.md#adb) is the bus of the Mac keyboard and mouse. The
[mac-classic module](module.md) has a host driver for the ADB transceiver of
the SE and the Classic, a generic ADB bus API, input drivers for the
keyboard and the mouse, and a helper that turns key events into characters
with the Mac US layout. This page is the reference for them. The hardware
side (transceiver states, VIA bits) is in the
[Hardware reference](hardware-reference.md#adb-transceiver).

**Status:** <span class="status-hw">real Mac</span> The keyboard works in
the Zephyr shell and in `opencode`. <span class="status-emu">emulator</span>
The mouse, the service request scan, and all timing values.

## Use

Both boards enable the bus and the keyboard. To receive keys in an
application you need `CONFIG_INPUT=y` and `CONFIG_ADB=y`.

1. Register an input callback for the keyboard device:

    ```c
    static void key_cb(struct input_event *evt, void *user_data)
    {
        /* evt->code is an INPUT_KEY_* code, evt->value 1 = press, 0 = release */
    }
    INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(adb_kbd)), key_cb, NULL);
    ```

2. To get characters, pass the events to the keymap helper
   (`CONFIG_INPUT_ADB_KEYMAP`): `mac_keymap_update()` tracks the modifier
   keys and `mac_keymap_translate()` returns the character with flags.

3. To use the mouse, enable its node in an overlay; it is disabled in both
   boards:

    ```devicetree
    &adb_mouse {
    	status = "okay";
    };
    ```

You should see `INPUT_EV_KEY` events with the value 1 for a press and 0 for
a release, and `INPUT_REL_X`, `INPUT_REL_Y` and `INPUT_BTN_LEFT` events from
the mouse. The sample `samples/adb_echo` shows all of it
([Development environment](development.md#samples)).

The games use such a callback for held keys. Programs that need typed
text with modifiers and auto-repeat take it from the keyboard layer of the
opencode terminal with `maccon_kbd_redirect()`
([Adding a full-screen program](development.md#adding-a-full-screen-program)).

## Configuration

### Kconfig options

The following table lists the options (`drivers/adb/Kconfig`,
`drivers/input/Kconfig`).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_ADB` | n | ADB host drivers and the bus API |
| `CONFIG_ADB_MAC_VIA` | y with an enabled `apple,mac-adb` node | the host driver for the SE and Classic |
| `CONFIG_ADB_MAC_VIA_STEP_TIMEOUT_MS` | 40 | timeout for one step of a transaction |
| `CONFIG_ADB_MAC_VIA_SETTLE_MS` | 4 | settle time of the bus after Listen and Flush |
| `CONFIG_ADB_MAC_VIA_ENUMERATE` | y | reset and enumerate the bus at boot, from the system work queue |
| `CONFIG_ADB_INIT_PRIORITY` | 60 | init priority of the host driver |
| `CONFIG_INPUT_ADB_KBD` | y with an enabled `apple,adb-keyboard` node | the keyboard driver |
| `CONFIG_INPUT_ADB_KBD_CAPSLOCK_PULSE` | y | report each change of ++caps-lock++ as a press followed by a release |
| `CONFIG_INPUT_ADB_MOUSE` | y with an enabled `apple,adb-mouse` node | the mouse driver |
| `CONFIG_INPUT_ADB_KEYMAP` | n | the keymap helper |
| `CONFIG_ADB_VIA_EMUL` | y with a `zephyr,adb-via-emul` node | tests only: the emulated VIA, transceiver, keyboard and mouse |
| `CONFIG_ADB_VIA_EMUL_TICK_US` | 100 | tests only: tick of the emulated transceiver |

### Devicetree

The bindings are in `dts/bindings/adb/`: `apple,mac-adb` (bus `adb`),
`apple,adb-keyboard`, `apple,adb-mouse` and `zephyr,adb-via-emul` (tests
only). `mac68k_se.dtsi` defines the bus as a child of the VIA interrupt
controller, with the shift register interrupt (`interrupts = <2>`):

```devicetree
&adb {
	status = "okay";
	poll-interval-ms = <16>;
	#address-cells = <1>;
	#size-cells = <0>;

	adb_kbd: keyboard@2 {
		compatible = "apple,adb-keyboard";
		reg = <2>;
	};

	adb_mouse: mouse@3 {
		compatible = "apple,adb-mouse";
		reg = <3>;
	};
};
```

The following table lists the properties.

| Property | Default | Meaning |
|---|---|---|
| `interrupts` | required | the VIA interrupt line of the shift register, 2 |
| `poll-interval-ms` | 16 | period of the host's own Talk register 0 to the primary device; 0 switches it off |
| `reg` (device nodes) | required | the ADB address: 2 for a keyboard, 3 for a mouse |

## Protocol

The driver talks to the transceiver as follows. The meaning of the states
ST0 to ST3 is in the
[Hardware reference](hardware-reference.md#adb-transceiver).

* **Command.** The driver switches the shift register to output, writes
  the command byte and sets state 0. If /INT is low at the shift register
  interrupt, the transceiver has refused the command because a Report is
  pending. The driver reads the Report and sends the command again.
* **Talk.** The driver switches the shift register to input and sets state
  1, then alternates between states 1 and 2 for each byte. /INT low means
  a device timeout on byte 0 (`-ENODEV`), a service request from another
  device on byte 1, and the end of the data on later bytes. The
  transaction ends with state 3. From then on the transceiver polls this
  Talk by itself.
* **Listen.** The data bytes go out in states 1 and 2. State 3 makes the
  transceiver run the Listen on the bus; a settle time follows.
* **SendReset and Flush.** They run right after the command byte.
* **Report.** In idle (state 3) a shift register interrupt with /INT low
  carries data that the transceiver polled; it is read like a Talk.
* **Service request.** The driver sends Talk register 0 to every present
  or polled address except the current one until a device answers. It then
  points the transceiver back at the primary device (the lowest polled
  address, normally the keyboard). If no device answers, it backs off until
  the next poll period.
* **Keepalive.** The transceiver sends a byte again after 500 ms without a
  state change. In idle with /INT high the driver counts it as spurious and
  ignores it.
* **Step timeout.** If a transaction makes no step for
  `CONFIG_ADB_MAC_VIA_STEP_TIMEOUT_MS`, the driver aborts with
  `-ETIMEDOUT`, puts the transceiver back into idle and lets it settle.
* **Periodic poll.** The driver sends Talk register 0 to the primary device
  every `poll-interval-ms`, because the transceiver can stop polling by
  itself.

## API

### Bus

The following functions are declared in
[`include/zephyr/drivers/adb.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/zephyr/drivers/adb.h).

| Function | Purpose |
|---|---|
| `adb_transfer(bus, cmd, tx, tx_len, rx, &rx_len, timeout)` | one raw transaction |
| `adb_talk(bus, addr, reg, buf, &len)` | Talk; returns 0, `-ENODEV` (no reply) or `-ETIMEDOUT` |
| `adb_listen(bus, addr, reg, data, len)` | Listen with 2 to 8 bytes |
| `adb_flush(bus, addr)` | Flush |
| `adb_reset(bus)` | SendReset |
| `adb_enumerate(bus, timeout)` | SendReset, then Talk register 3 to addresses 1 to 15; returns the number of devices |
| `adb_get_device_info(bus, addr, &info)` | presence and handler ID of a device |
| `adb_register_poll_handler(bus, addr, handler, user_data)` | registers a handler and adds the address to the poll set |
| `adb_set_autopoll(bus, mask)` | sets the poll set |

Poll handlers run in the system work queue. They are called for Talk
register 0 data that the host fetched by itself (a Report, a service
request scan, the periodic poll). The reply to an explicit `adb_talk()`
goes only to the caller.
`include/zephyr/drivers/adb/adb_mac_via.h` declares
`adb_mac_via_get_stats()` (interrupts, refused commands, service requests,
timeouts).

### Keyboard and keymap

The following functions are declared in
[`include/zephyr/input/input_adb.h`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/include/zephyr/input/input_adb.h).

| Function | Purpose |
|---|---|
| `adb_keycode_to_input()` | table of 128 entries from ADB key codes to `INPUT_KEY_*`: Command is `INPUT_KEY_LEFTMETA`, Option `INPUT_KEY_LEFTALT`, Delete `INPUT_KEY_BACKSPACE`, Power `INPUT_KEY_POWER` |
| `mac_keymap_update()`, `mac_keymap_translate()` | key events to ASCII and control characters, with the flags `MAC_KEYMAP_CMD`, `MAC_KEYMAP_OPT` and `MAC_KEYMAP_CANCEL` |
| `mac_keymap_is_cancel()` | true for ++cmd+period++ and ++ctrl+c++ |
| `input_adb_kbd_caps_locked()` | state of ++caps-lock++ |

++caps-lock++ is a locking key: ADB reports it as held while it is locked.
With `CONFIG_INPUT_ADB_KBD_CAPSLOCK_PULSE` the driver reports each change
as a press followed by a release.

ADB keyboards do not repeat keys, and neither does the driver. Programs
that want auto-repeat do it themselves; the opencode terminal does
([maccon](maccon.md)).

## How it works

### Use of the VIA

The driver uses the VIA only through `include/mac/via.h` of the module. The
following table shows how.

| VIA resource | Use |
|---|---|
| Shift register (register 10) | command byte, Listen data, Talk and Report data. Reading or writing it clears the shift register interrupt flag. |
| ACR bits 4 to 2 | `011` to shift in and `111` to shift out under the external clock, changed with `mac_via_update()` in the order the ROM uses. The timer bits 7 to 5 are never touched. |
| Port B, PB4 and PB5 | the state outputs, changed atomically, so the RTC, SCSI mask and sound bits stay as they are |
| Port B, PB3 | /INT of the transceiver (0 = asserted), sampled at every shift register interrupt, as the ROM does |
| Interrupt | line 2 of the `apple,mac-via` interrupt controller, connected with `IRQ_CONNECT()`. The handler clears its own flag. |
| Timers 1 and 2 | not used: timeouts, settle delays and the poll period use `k_timer` |
| PCR | not written |

At init the driver switches the shift register interrupt off, sets the
port B directions, sets state 3, switches the shift register to input,
reads it once, clears the flag, connects the handler and enables the
interrupt.

### The step watchdog

To keep the interrupt handler cheap, the watchdog timer is not restarted
for every byte and not stopped after every transaction. It is armed when a
transaction starts, arms itself again while steps are made and lapses when
the engine is idle. A stall is therefore detected one to two step timeouts
after the last step.

### Provenance

The driver was written from descriptions of the hardware, not from other
code. Its sources are cited in the code: `mac_rom` `se/os/adb_mgr.s` and
`include/hwregs.inc`, the transceiver model of Snow
(`core/src/mac/adb/transceiver.rs`), MAME `adbmodem.cpp`, `macadb.cpp` and
`mac128.cpp` (for facts), and *Inside Macintosh* volume V, chapter 20
([References](hardware-reference.md#references)).

## Tests

The suite `tests/drivers/adb` runs the host driver and the input drivers
against `drivers/adb/adb_via_emul.c`: a model of the VIA shift register,
ACR, IFR, IER and port B, of the transceiver (protocol and timing as in
Snow: 90 µs per shift, 1.9 ms per command, 260 µs reply timeout, 800 µs
per byte, 3 ms reset, polling, Report, refused command, keepalive), and of
a keyboard at address 2 and a mouse at address 3.

The model sits behind `emul/include/mac/via.h`, a header with the same API
as the real one, which is on the include path only with
`CONFIG_ADB_VIA_EMUL`. While the shift register interrupt is pending and
enabled, the model raises the interrupt line of the `adb` node. On
[native_sim](glossary.md#native-simulator) the handler then runs in interrupt
context; on `qemu_m68k` the model calls the entry of the interrupt table
directly.

The following table lists the 11 tests.

| Test | Covers |
|---|---|
| `test_01_reset_and_enumeration` | SendReset and Talk register 3 to addresses 1 to 15: keyboard at 2 (handler 2), mouse at 3 (handler 1), nothing else |
| `test_02_key_press_release` | Talk register 0 and Report give `INPUT_KEY_A` with value 1, then 0 |
| `test_03_two_keys_one_packet` | two transitions in one reply, in order |
| `test_04_modifiers_and_keymap` | Shift, Control, Option, Command, ASCII, the two cancel chords, locking and unlocking ++caps-lock++ |
| `test_05_power_key` | the codes `7F 7F` and `FF FF` |
| `test_06_mouse_srq` | mouse data through a service request while the keyboard is polled; movement and button |
| `test_07_timeouts` | Talk to an absent address and to an unplugged keyboard gives `-ENODEV`; a stuck transceiver gives `-ETIMEDOUT`, and the driver recovers |
| `test_08_listen_flush` | Listen register 2 (LEDs) and register 3 (address change); Flush drops queued keys |
| `test_09_soak` | 2000 random key transitions mixed with mouse traffic: all delivered in order, no key stuck |
| `test_10_keycode_table` | sanity of the key code table |
| `test_11_via_interface` | the init sequence; timer bits of ACR and foreign bits of port B preserved; idle state 3; work done in the interrupt handler |

To run the suite (environment:
[Development environment](development.md#environment); all tests:
[Testing](testing.md)):

```shell
west twister -T tests/drivers/adb -p native_sim -p native_sim/native/64 \
    -p qemu_m68k/qemu_virt_m68k_m68000
```

The 11 tests pass on all three platforms.

`samples/adb_echo/snow_echo.sh` builds the sample for `mac_se`, boots it in
Snow and types with Snow's ADB keyboard: text, Shift, ++cmd+period++,
++ctrl+c++, ++caps-lock++ and a mouse movement. It checks the echo on the
serial port and takes a screenshot.

The script then runs `samples/adb_echo/snow_echo.py`, which boots the sample
again and uses Snow's ADB mouse
([control commands](emulator.md#control-commands)): moves, a click, the
button held for two seconds, moves and keys while it is held, the release,
moves of up to 1000 counts in each direction, and drags. After each step it
reads the sums that the sample keeps in `adb_echo_mouse`. It checks that the
driver reports the counts of the commands, that the movement of a drag lies
between the press and the release, and that the button changes only when a
command says so. The 29 checks pass in Snow.

![Booting Zephyr OS, ADB echo on mac_se, Keyboard ready, ADB-ECHO-READY - type something, then the echoed text Hello ADB!, caps:ABCxyz and a mouse report mouse 20,10 btn 0](screenshots/m3-adb-echo.png)
/// caption
`samples/adb_echo` in Snow: the echoed keys and the mouse report
///

## Limits

* The timing values are assumptions: the step timeout of 40 ms, the settle
  time of 4 ms after Listen and Flush (3 ms more after SendReset) and the
  poll period of 16 ms come from *Inside Macintosh* and from Snow's model.
  The timing of the real transceiver, and how fast it clocks the shift
  register after a state change, are not measured. The keyboard works with
  these values on the real Mac.
* The meaning of /INT in each state is confirmed against Snow and the
  decision points of the ROM, not against the firmware of the transceiver.
* A refused command (a Report against a new command) is handled the way
  Snow models it; on the real Mac this is not verified.
* On the real Mac the feel of the key repeat, ++caps-lock++ and a key held
  since power-on are not verified
  ([hardware checklist](hardware.md#hardware-checklist)).
* The mouse has run only in Snow, and its node is disabled in both boards.
* Snow's keyboard drops keys pressed before the ROM has set up ADB.
* One `apple,mac-adb` instance is supported; the Mac has one.
* The right-hand modifier keys of an extended keyboard need handler 3. The
  driver does not switch to it; the keyboard stays at handler 2.
* There is no auto-repeat in the driver.
