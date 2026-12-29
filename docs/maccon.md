---
title: "opencode terminal"
description: "The opencode shell command: maccon on the Mac and the macterm bridge on the PC, with keys, options, connection states and tests."
---

# opencode: a terminal for opencode sessions on the Mac

`opencode` is a command of the Zephyr shell that turns the Mac screen into a
terminal for [opencode](https://opencode.ai). The Mac side,
[maccon](glossary.md#maccon), connects over TCP to
[macterm](glossary.md#macterm) (`host/macterm/macterm.py`), a telnet-lite
bridge on the PC that runs the opencode sessions. maccon has a status bar,
local scrollback and a line editor with history.

**Status:** <span class="status-hw">real Mac</span> `opencode` through
macterm works on the real Macintosh Classic over the
[BlueSCSI](glossary.md#bluescsi) WiFi.

The screen has four parts:

```text
 maccon | 10.0.0.3:2323 | CONNECTED | ready      [TX] [RX] tx 2K rx 31K   <- status bar
 [connected to 10.0.0.3:2323]                                             <- output, 30 rows
   opencode via macterm  -  /help for commands
 ...
 ──────────────────────────────────────────────────                          <- rule
 > type here_                                                                <- input line
```

![Status bar with the text maccon, 10.0.0.1:2525, CONNECTED, ready, below it the macterm banner 'opencode via macterm - /help for commands', a rule and the input line with a block cursor](screenshots/e2e-4-opencode.png)
/// caption
`opencode` in Snow, just after the connection: status bar, output region,
rule and input line
///

## Use

You need:

* macterm running on the PC, with `opencode` on its `PATH`
  ([The PC](hardware.md#the-pc), details in [macterm](#macterm)).
* On a Windows PC with WSL2, the inbound firewall rules for TCP port 2323
  ([Windows firewall](#windows-firewall-wsl2)).
* The Mac on the network with an IPv4 address ([Network](network.md)).

Steps:

1. On the PC, start macterm unless it already runs:

    ```shell
    python3 host/macterm/macterm.py --port 2323
    ```

2. On the Mac, start the terminal from the Zephyr shell. Without arguments
   it connects to `CONFIG_MACCON_SERVER` on port `CONFIG_MACCON_PORT`:

    ```console
    mac:~$ opencode
    opencode via macterm at 10.0.0.3:2323 (Cmd-Q or :quit returns here)
    ```

3. To use another server, give its address and port:

    ```console
    mac:~$ opencode <pc-ip> <port>
    ```

    `<pc-ip>` is the IPv4 address or host name of the PC and `<port>` the
    macterm port. Both stay in effect until the next reboot.

4. Type a prompt and press ++"Return"++. A line that starts with `/` is a
   macterm command, for example `/help`, `/status`, `/sessions`, `/resume`
   or `/new`.
5. Press ++ctrl+c++ or ++cmd+period++ to cancel a running reply.
6. Press ++cmd+q++, or type `:quit`, to return to the Zephyr shell.

You should see the status bar change from `CONNECTING` to `CONNECTED` and
`ready`, then the macterm banner `opencode via macterm  -  /help for
commands` and the prompt `> `. While a reply runs the status bar shows
`busy`.

The address 10.0.0.3 is the PC in the example setup
([Network](network.md#addresses)).

!!! tip "Start at boot"

    With `CONFIG_MACCON_SHELL_AUTOSTART_S=<n>` the shell runs `opencode`
    by itself `<n>` seconds after boot.

All arguments: [opencode](shell-commands.md#opencode).

## Keys

The keys come from the [ADB](glossary.md#adb) keyboard and, with
`CONFIG_MACCON_INPUT_UART`, from a terminal on the serial port.

| Key | Action |
|---|---|
| ++"Return"++ | send the line |
| ++ctrl+c++ or ++cmd+period++ | cancel the running reply (sends the byte 0x03) and discard the input line |
| ++up++, ++down++ | previous or next line of the history |
| ++page-up++, ++page-down++ | scroll the output by a page |
| ++shift+up++, ++shift+down++ | scroll the output by a page |
| ++cmd+up++, ++cmd+down++ | scroll the output by a line (also with ++ctrl++) |
| ++cmd+home++ | scroll to the oldest line (also ++ctrl+home++) |
| ++cmd+end++ | back to the live output (also ++ctrl+end++) |
| ++left++, ++right++ | move the cursor (also ++ctrl+b++, ++ctrl+f++) |
| ++home++, ++end++ | start or end of the line (also ++ctrl+a++, ++ctrl+e++) |
| ++"Delete"++ | delete the character before the cursor |
| ++delete++ or ++ctrl+d++ | delete the character at the cursor |
| ++ctrl+w++ | delete the word before the cursor |
| ++ctrl+k++ | delete from the cursor to the end of the line |
| ++esc++ or ++ctrl+u++ | clear the line |
| ++ctrl+l++ or ++cmd+l++ | redraw the screen |
| ++cmd+r++ | reconnect |
| ++cmd+k++ | disconnect |
| ++cmd+q++ | back to the Zephyr shell |

After `/quit`, when macterm has closed the connection, any key returns to
the Zephyr shell. ++"Return"++ and ++cmd++ chords do not auto-repeat.

## Configuration

The options are in
[modules/mac-classic/subsys/maccon/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/subsys/maccon/Kconfig).
`app/zephyr-mac/prj.conf` switches `CONFIG_MACCON` and `CONFIG_MACCON_APP`
on. Overview of all features: [Configuration](configuration.md#features).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MACCON` | n | core library: telnet-lite, scrollback, line editor, UI |
| `CONFIG_MACCON_APP` | n | runtime: main loop, connection, terminal and input backends |
| `CONFIG_MACCON_SERVER` | `"10.0.0.3"` | macterm server, IPv4 address or host name |
| `CONFIG_MACCON_PORT` | 2323 | macterm TCP port |
| `CONFIG_MACCON_AUTOCONNECT` | y | connect when maccon starts; the `opencode` command always connects |
| `CONFIG_MACCON_AUTOSIZE` | y | send `/width` and `/rows` for the local screen size |
| `CONFIG_MACCON_WIDTH_MARGIN` | 1 | columns left free when sending `/width` (84 on the 85-column screen) |
| `CONFIG_MACCON_SCROLLBACK_LINES` | 2000 | scrollback lines; RAM is lines × (columns + 1): 172 KB at 85 columns |
| `CONFIG_MACCON_LINE_MAX` | 512 | maximum length of the input line |
| `CONFIG_MACCON_HISTORY_ENTRIES` | 32 | lines kept in the history |
| `CONFIG_MACCON_HISTORY_POOL` | 4096 | bytes for the history |
| `CONFIG_MACCON_CONNECT_TIMEOUT` | 10 | TCP connect timeout in seconds |
| `CONFIG_MACCON_BACKOFF_MAX` | 30 | longest wait between two connection attempts in seconds |
| `CONFIG_MACCON_KEEPALIVE` | 300 | send `IAC NOP` after this many idle seconds; 0 switches it off |
| `CONFIG_MACCON_POLL_MS` | 20 | period of the main loop in ms |
| `CONFIG_MACCON_RX_FLUSH_MS` | 100 | longest time between two screen updates while server data keeps arriving, in ms |
| `CONFIG_MACCON_NET` | y with `CONFIG_NET_SOCKETS` | network connection to macterm |
| `CONFIG_MACCON_WAIT_IPV4` | y with `CONFIG_NET_NATIVE_IPV4` | wait for an IPv4 address before connecting |
| `CONFIG_MACCON_FAKE_SERVER` | y without `CONFIG_MACCON_NET` | built-in imitation of macterm for UI tests without a network |
| `CONFIG_MACCON_TERM_MACTEXT` | y with `CONFIG_MAC_TEXT_CONSOLE` | draw on the Mac screen |
| `CONFIG_MACCON_TERM_UART` | y without `CONFIG_MACCON_TERM_MACTEXT` | console UART backends: stream (dumb terminal) and ANSI (VT100 grid) |
| `CONFIG_MACCON_TERM_UART_ANSI_DEFAULT` | n | use the ANSI grid on the UART by default |
| `CONFIG_MACCON_TERM_COLS` | 85 | columns of the UART terminal |
| `CONFIG_MACCON_TERM_ROWS` | 34 | rows of the UART terminal |
| `CONFIG_MACCON_INPUT_UART` | y with `CONFIG_MACCON_TERM_UART` | keys from the console UART (VT100 escape sequences) |
| `CONFIG_MACCON_INPUT_KBD` | y with `CONFIG_INPUT` | keys from the ADB keyboard |
| `CONFIG_MACCON_KBD_REPEAT_DELAY` | 500 | delay before a held key repeats, in ms; 0 switches auto-repeat off |
| `CONFIG_MACCON_KBD_REPEAT_RATE` | 30 | period of the auto-repeat in ms |
| `CONFIG_MACCON_KBD_REPEAT_MAX_MS` | 15000 | stop an auto-repeat after this long, in case a key-up event is lost |
| `CONFIG_MACCON_SHELL` | y with `CONFIG_SHELL_BACKEND_MAC` | the shell commands `opencode` and `maccon` |
| `CONFIG_MACCON_SHELL_AUTOSTART_S` | 0 | run `opencode` this many seconds after boot; 0 switches it off |

The builds set these values:

| File | Setting |
|---|---|
| `app/zephyr-mac/boards/mac_classic.conf` | `CONFIG_MACCON_SERVER="10.0.0.3"`, `CONFIG_MACCON_TERM_MACTEXT=y`, `CONFIG_MACCON_INPUT_UART=y` |
| `app/zephyr-mac/boards/mac_se.conf` | `CONFIG_MACCON_TERM_MACTEXT=y`, `CONFIG_MACCON_INPUT_UART=y` |
| `app/zephyr-mac/emu.conf` | `CONFIG_MACCON_SERVER="10.0.0.1"` |
| `app/zephyr-mac/boards/native_sim.conf` | `CONFIG_MACCON_SERVER="127.0.0.1"` |

`CONFIG_MACCON_INPUT_UART` on the Mac boards makes the keys of the serial
port (SCC) work too, for debugging.

## Local commands

A line that starts with `:` is a command for maccon itself and is not sent
to macterm. To send a line that starts with a colon, type two: `::text`
sends `:text`.

| Command | Action |
|---|---|
| `:connect [host[:port]]` | connect again, optionally to another server |
| `:disconnect` | close the connection and stay offline |
| `:clear` | clear the output and the scrollback |
| `:ip` | show the Mac's IPv4 address |
| `:about` | show the maccon and Zephyr versions, the board, the screen size and the scrollback size |
| `:help` or `:?` | show the keys and the local commands |
| `:quit` or `:exit` | back to the Zephyr shell |

## macterm

macterm (`host/macterm/macterm.py`) is the program on the PC that maccon
talks to. It listens for telnet connections and runs every prompt with
`opencode run --format json`, then sends the reply as word-wrapped 7-bit
ASCII. It needs Python 3 (standard library only) and the `opencode`
program. It is started like this:

```shell
python3 host/macterm/macterm.py --port 2323
```

These options matter for maccon:

| Option | Default | Meaning |
|---|---|---|
| `--port <port>` | 2323 | TCP port to listen on; must match `CONFIG_MACCON_PORT` |
| `--host <address>` | `0.0.0.0` | address to listen on |
| `--allow <cidr>` | private ranges | client network that may connect; can be given several times |
| `--dir <directory>` | current directory | project directory of the opencode sessions |
| `--width <n>` | 80 | line width; maccon sets it with `/width` |
| `--rows <n>` | 24 | screen rows; maccon sets it with `/rows` |
| `--server-echo` | off | macterm echoes typed characters |
| `--page` | off | macterm pauses after every screenful |
| `--opencode <path>` | `opencode` from `PATH` | the opencode program to run |

!!! warning "No `--server-echo`, no `--page`"

    Run macterm without `--server-echo` and without `--page`: maccon echoes
    the input and pages the output locally.

Telnet is not encrypted, so macterm accepts clients only from private,
link-local and loopback networks: 127.0.0.0/8, 10.0.0.0/8, 172.16.0.0/12,
192.168.0.0/16, 169.254.0.0/16 and their IPv6 counterparts. With the
environment variable `MACTERM_PASSWORD` set, macterm asks for that password
first. maccon does not echo or store what is typed at the `Password:`
prompt.

macterm understands these commands:

| Command | Action |
|---|---|
| `/help` | list the commands |
| `/new` | start a new session |
| `/sessions [n]` | list recent sessions |
| `/resume <n\|id\|last>` | continue a session |
| `/status` | show the current settings |
| `/model <provider/model#variant>` | set the model; empty for the default |
| `/agent <name>` | set the agent; empty for the default |
| `/auto [on\|off]` | approve tool permissions automatically |
| `/verbose [on\|off]` | show tool output |
| `/think [on\|off]` | show model thinking |
| `/page [on\|off]` | pause after every screenful |
| `/width <n>`, `/rows <n>` | terminal size, 20 to 250 |
| `/cd <directory>` | change the project directory |
| `/quit` | disconnect (also `/exit`, `/bye`) |

For a permanent setup, `host/macterm/` has two helpers. Both expect a copy
of the directory in `~/macterm`:

* `macterm.service` is a systemd user unit that runs macterm on port 2323
  with the home directory as project directory and restarts it on failure.
* `macterm-start.sh` starts macterm in the background unless something
  already listens on port 2323, for WSL without systemd. It is safe to call
  repeatedly, for example from `~/.profile`, and logs to
  `~/macterm/macterm.log`.

### Windows firewall (WSL2)

Under WSL2 with mirrored networking, the Mac reaches macterm only with two
inbound rules for TCP port 2323: one in the Hyper-V firewall and one in
the Windows firewall. Run the following once in an administrator
PowerShell:

```powershell
New-NetFirewallHyperVRule -Name macterm-2323 -DisplayName "macterm 2323" -Direction Inbound `
  -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 2323 -Action Allow
New-NetFirewallRule -DisplayName "macterm 2323" -Direction Inbound -Protocol TCP -LocalPort 2323 `
  -Action Allow -Profile Any
```

For another port, change the number in both rules.

!!! warning "Without the rules"

    The connection from the Mac times out: `opencode` stays in `CONNECTING`
    or `RETRY`.

## How it works

The design decision behind maccon (a telnet-lite client with local line
editor and scrollback) is listed in [Design](design.md#key-decisions).

```text
 keys: input_kbd (ADB) ──┐                        ┌── term_mactext ── mt_* (Mac screen)
       input_uart (SCC) ─┼─► k_msgq ─► ui.c ──────┼── term_uart ANSI grid
                         │            │  ▲        └── term_uart stream
                         │   line editor │ server text (sanitized)
                         │   scrollback  │
                         ▼            ▼  │
                   maccon.c: connection state machine ── telnet.c ── TCP socket ── macterm
```

* **One thread.** `maccon_run()` runs in the shell thread. It polls the
  socket (`CONFIG_MACCON_POLL_MS`), drains the key queue
  (`maccon_key_push()` is ISR safe), runs the timers (back-off, keepalive,
  key repeat) and flushes the UI. The shell hands over the screen with
  `shell_mac_suspend()`
  ([Adding a full-screen program](development.md#adding-a-full-screen-program)).
* **Connection states.** The status bar shows `OFFLINE`, `NO IP`,
  `CONNECTING` (non-blocking, `CONFIG_MACCON_CONNECT_TIMEOUT`), `CONNECTED`
  and, after an error, `RETRY`. The back-off is 1, 2, 4 ... seconds up to
  `CONFIG_MACCON_BACKOFF_MAX` and starts at 1 again after a connection that
  lasted more than 10 s. After `/quit` and `:disconnect` maccon stays
  offline; `:connect` and ++cmd+r++ reconnect.
* **Waiting for an address.** With `CONFIG_MACCON_WAIT_IPV4`, maccon waits
  for `NET_EVENT_IPV4_ADDR_ADD` and starts DHCPv4 itself if nothing else
  configured the interface.
* **telnet-lite.** maccon answers DO and WILL SGA, accepts WILL ECHO (local
  echo is then off), refuses every other option and skips subnegotiation.
  Received text is reduced to printable ASCII plus CR, LF, BS, TAB and BEL;
  bytes ≥ 0x80 are dropped. The keepalive is `IAC NOP` after
  `CONFIG_MACCON_KEEPALIVE` idle seconds.
* **macterm conventions** (`include/maccon/ui.h`). The prompt is `\r\n> `.
  Output that ends in `> ` means "ready", a sent line means "busy". Cancel
  is the byte 0x03. The session id from the lines `session : ...`,
  `Resumed ...` and `Next prompt starts a new session.` goes to the status
  bar.
* **Autosize.** After the first prompt maccon sends `/width 84` and
  `/rows 30` (the columns minus `CONFIG_MACCON_WIDTH_MARGIN`, and the
  output rows) and hides the replies. It does so again after every
  reconnect.
* **Rendering.** The UI keeps a shadow of the screen and draws only the
  spans that changed. New output scrolls the output region with one
  `mt_scroll` per batch and draws only the new lines. While the server
  keeps sending, the screen is updated at most every
  `CONFIG_MACCON_RX_FLUSH_MS`, because a scroll by several lines costs
  about as much as a scroll by one line.
* **Status bar.** It shows `[TX]` and `[RX]` while data moves, the byte
  totals of the connection and, while the output is scrolled back,
  `SCROLLED` with the number of lines.

The code is in two directories under `modules/mac-classic/subsys/maccon/`,
with the headers in `modules/mac-classic/include/maccon/`:

| Directory | Content |
|---|---|
| `core/` | portable code: `telnet.c`, `sb.c` (scrollback), `lineedit.c`, `vtkeys.c`, `ui.c` |
| `runtime/` | `maccon.c`, `shell_maccon.c`, `term_mactext.c`, `term_uart.c`, `input_kbd.c`, `input_uart.c` and the [native_sim](glossary.md#native-simulator) helpers |

### Performance

Measured in [Snow](glossary.md#snow) at the emulated 7.83 MHz: the reply to
`/help` (about 920 characters) takes 0.76 to 1.83 s, which is 500 to 1200
characters per second. The table renderer, batched drawing and jump scroll
of the text console roughly double the text throughput; the
[textbench](shell-commands.md#textbench) command measures it.

## Tests

The environment is described in [Development](development.md), all tests
in [Testing](testing.md).

```shell
west twister -T tests/maccon -p native_sim -p qemu_m68k/qemu_virt_m68k_m68000
tests/e2e/snow_maccon_e2e.sh
```

* `tests/maccon/core` is the [twister](glossary.md#twister) suite for the
  portable code: telnet-lite, scrollback, line editor, key decoder and UI.
* `tests/e2e/snow_maccon_e2e.sh` boots the `mac_se` emulator image
  (`emu.conf`) in Snow and runs `opencode` against a local macterm on a
  free port. It checks the banner, `/help`, `/status`, cancel, ++cmd+q++
  and `:quit` back to the shell, and `macos`. With `--prompts 1` it also
  sends one real prompt ("Reply with only the word OK"), with
  `--prompts 2` a second one that it cancels with ++cmd+period++.
* `tests/e2e/maccon_native_e2e.py` runs maccon as a native_sim program on
  the PC against a real macterm and restarts macterm to check the
  reconnect (command in [Testing](testing.md#host-side-tests)).

The Snow test writes these screenshots:

<div class="grid" markdown>

![Zephyr shell with the end of the help output, 'kernel version' answering 'Zephyr version 4.5.99' and the table of 'mac info' with board mac_se, ROM, RAM, boot, clock, screen and two SCSI devices](screenshots/e2e-2-shell.png)
/// caption
The Zephyr shell after boot: `help`, `kernel version` and `mac info`
///

![Output of 'net iface': interface eth0, link address 00:80:19:80:1D:43, IPv4 address 10.0.0.2 'DHCP preferred', gateway 10.0.0.1, DHCPv4 state 'bound'](screenshots/e2e-3-net-iface.png)
/// caption
`net iface`: the DHCP lease from Snow's NAT
///

![maccon after '/help': the macterm command list from '/new start a new session' to '/quit disconnect', then an empty prompt](screenshots/e2e-5-help.png)
/// caption
`/help` answered by macterm
///

![maccon after '/status': session '(new)', dir, model and agent '(default)', auto 'off', screen '84x30, paging off'](screenshots/e2e-6-status.png)
/// caption
`/status`: macterm reports the size 84x30 that maccon set
///

![maccon with the prompt 'Reply with only the word OK, use no tools' and the reply 'OK'](screenshots/e2e-8-prompt.png)
/// caption
A real prompt and its reply (`--prompts 1`)
///

![maccon with the prompt 'Count slowly from 1 to 200, one number per line, use no tools' followed by the line 'cancelled' in brackets and a new prompt](screenshots/e2e-9-cancel-running.png)
/// caption
A running reply cancelled with ++cmd+period++ (`--prompts 2`)
///

</div>

The other screenshots of the run are `docs/screenshots/e2e-*.png` in the
[screenshots directory](https://github.com/benjaminSchilling33/zephyntosh/tree/main/docs/screenshots).

A build without a network connection gets `CONFIG_MACCON_FAKE_SERVER`
instead: maccon answers with a macterm-like banner, prompt and echo itself,
so the screen and keyboard path can be tested alone.

![Status bar with 10.0.0.3:2323 and CONNECTED, the banner 'opencode via macterm - /help for commands' and the line '(maccon built-in fake server: no network in this build)'](screenshots/m5-fake-server.png)
/// caption
The built-in fake server (`CONFIG_MACCON_FAKE_SERVER`): the banner says
that this build has no network
///

## Limits

* `opencode` runs only in the Zephyr shell on the Mac screen, not in a
  shell on the serial port.
* maccon guesses idle and busy from a trailing `> `; a machine-readable
  marker from macterm (telnet GA after the prompt) would be more reliable.
* The screen size is set with the `/width` and `/rows` commands and their
  hidden replies; telnet NAWS (RFC 1073) would replace both.
* The session id in the status bar can go stale; a fixed-form session line
  from macterm with every prompt would fix that.
* Cancel round trips are not reliable; an explicit `[cancelled]`
  acknowledgement from macterm that always ends with the prompt would make
  them so.
* Bytes ≥ 0x80 from the server are dropped without a replacement. macterm
  converts its output to 7-bit ASCII (quotes, dashes, box drawing), so this
  matters only for other telnet servers.
* The connection is plain telnet without encryption; the only protection
  is macterm's client address check and the optional password.
