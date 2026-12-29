---
title: "Web browser (zweb)"
description: "zweb, a text-mode web browser for the Zephyr shell on the Mac, and zwebproxy, the PC proxy that fetches and renders the pages."
---

# zweb: a text-mode web browser

`zweb` is a text-mode web browser for the Zephyr shell on the Mac screen.
The Mac (68000 at 7.83 MHz, 4 MB, 1-bit 512x342) cannot do TLS or lay out
HTML in useful time, so a small proxy on the PC does that work:
[zwebproxy](glossary.md#zwebproxy) (`tools/webproxy/zwebproxy.py`) fetches
http and https pages, renders them to pre-wrapped 7-bit ASCII with numbered
links and form fields, and sends the text to the Mac. The Mac side is a
pager and navigator.

**Status:** <span class="status-hw">real Mac</span> the start page and a
followed link, through zwebproxy on the PC.
<span class="status-emu">emulator</span> everything else on this page: the
tests and all figures are from [Snow](glossary.md#snow).

```text
 Macintosh Classic                              PC
 zweb (shell command)   --- TCP 8023 --->   zwebproxy.py  --- http/https --->  the web
  pager, history,       <-- text lines ---   fetch, gzip, charset, redirects,
  prompts, find                              HTML -> ASCII, links, forms, cookies
```

<div class="grid" markdown>

![zweb start page with the heading 'zweb - the web on a Macintosh Classic', a field 'Search the web', the list 'Text-friendly sites' with numbered links from Wikipedia to example.com, and a line of key hints at the bottom](screenshots/web-1-start.png)
/// caption
The start page (`about:start`), built into the proxy
///

![Wikipedia article 'Macintosh Classic' as wrapped text with numbered links, the position '32-63/351 17%' in the status bar and the heading 'History' in inverse video](screenshots/web-11-wikipedia.png)
/// caption
A Wikipedia article: 351 lines of text, links as numbers
///

</div>

## Use

You need:

* zwebproxy on the PC, which needs only Python 3
  ([The PC](hardware.md#the-pc), details in [The proxy](#the-proxy)).
* On a Windows PC with WSL2, the two inbound firewall rules for TCP port
  8023 ([Windows firewall](#windows-firewall-wsl2)).
  Without them the Mac's connection attempts time out.
* The Mac on the network with an IPv4 address ([Network](network.md)).

Steps:

1. On the PC, check that the proxy runs. The command prints the process
   `zwebproxy.py --port 8023`:

    ```shell
    pgrep -af zwebproxy
    ```

2. If it prints nothing, install and start the proxy from the repository:

    ```shell
    tools/webproxy/zwebproxy-start.sh --install
    ```

3. On the Mac, check the network: `net iface` shows the Mac's address and
   the ping to the PC answers.

    ```console
    mac:~$ net iface
    mac:~$ net ping <pc-ip>
    ```

    `<pc-ip>` is the address of the PC, 10.0.0.3 in the example setup
    ([Network](network.md#addresses)).

4. Start the browser:

    ```console
    mac:~$ zweb
    zweb via zwebproxy at 10.0.0.3:8023 (Q, Esc or Cmd-Q returns here)
    ```

5. Type a link number and press ++"Return"++ to follow a link, or press
   ++g++ and type a URL.
6. Press ++q++ to return to the Zephyr shell.

You should see the start page after a few seconds.

Other ways to start it:

* `zweb <url>` opens a page directly, for example
  `zweb en.wikipedia.org/wiki/Macintosh_Classic`.
* `zweb` without a URL shows the last page again without loading it, if
  there is one.
* `zweb <pc-ip>:<port>` uses another proxy. The proxy stays selected until
  the next reboot.
* `zweb -p <host>:<port>` selects the proxy by host name
  ([Proxy by host name](#proxy-by-host-name)).
* `netcfg dns` shows the DNS server and `netcfg dns <dns-ip>` sets it.

All arguments: [zweb](shell-commands.md#zweb),
[netcfg](shell-commands.md#netcfg).

## Keys

These keys work while a page is shown:

| Key | Action |
|---|---|
| ++space++, ++page-down++, ++"Return"++ or ++f++ | next screen (one line overlap) |
| ++b++ or ++page-up++ | previous screen |
| ++down++, ++up++ (also ++j++, ++k++) | one line down or up |
| ++home++, ++end++ (also ++less++, ++greater++) | top or end of the page |
| ++1++ ++2++ ++"Return"++ | follow link `[12]`, or edit form field `[12]` |
| ++h++, ++"Delete"++ or ++left++ | back in the history (the scroll position is restored) |
| ++r++ | reload |
| ++g++ | open a URL (++up++ in the prompt recalls the current URL) |
| ++s++ | web search (DuckDuckGo lite) |
| ++slash++ | find text on the page; the match is highlighted |
| ++n++ | next match |
| ++u++ | show the URL of the page |
| ++i++ | show the URL of a link |
| ++question++ | help page |
| ++cmd+period++ | stop loading |
| ++q++, ++esc++ or ++cmd+q++ | back to the Zephyr shell |

These keys work in a prompt (URL, search, find, link number, form field):

| Key | Action |
|---|---|
| ++"Return"++ | accept |
| ++esc++ | clear the line; on an empty line, close the prompt |
| ++"Delete"++ | delete a character; on an empty line, close the prompt |
| ++left++, ++right++, ++home++, ++end++ | move the cursor |
| ++up++, ++down++ | recall earlier entries |
| ++cmd+period++ or ++cmd+q++ | close the prompt |

## Messages

zweb writes these messages on the bottom line; `waiting for IPv4` appears
in the status bar at the top. `<host>:<port>` is the proxy.

| Message | Meaning and what to do |
|---|---|
| `cannot reach proxy <host>:<port> - firewall? see docs/zweb.md (connect timeout)` | No TCP connection after 4 retries: the firewall rules are missing, the proxy does not run, or the PC has another address (`zweb <pc-ip>`). |
| `... (connect error 111)` | The connection was refused: nothing listens on the port. |
| `connect timeout - retry 2/4 in 2 s (Cmd-. stops)` | zweb is still trying. ++cmd+period++ stops, ++r++ tries again later. |
| `connection closed - retry 1/4 ...` | The connection dropped. zweb reconnects and sends the request again; a half-loaded page is asked for again. |
| `no answer - retry ...` | Nothing was received for 75 s on an open connection (dead link): zweb reconnects. |
| `proxy <host>:<port>: <reason> - R tries again` | The last retry failed after an earlier connection had worked. ++r++ starts again. |
| `cannot resolve <name>` | DNS failed. Check `netcfg dns` or use the IPv4 address of the PC. |
| `waiting for IPv4` | The Mac has no address; zweb waits up to 30 s. |
| `... (no IPv4 address (net iface))` | The Mac still has no address after 30 s; check `net iface`. |
| `page expired - press R to reload` | The proxy was restarted or dropped the page from its cache. ++r++ fetches it again. |
| `page too long for zweb's buffer: the end is missing` | The page did not fit `CONFIG_MAC_WEB_PAGE_BUF` or `CONFIG_MAC_WEB_MAX_LINES`. |
| `stopped` | Loading was stopped with ++cmd+period++. |
| `Refused: ... local/private address` (as a page) | The proxy does not fetch from LAN or loopback addresses unless `--allow-dest` permits it. |

## Configuration

The options are in
[modules/mac-classic/subsys/web/Kconfig](https://github.com/benjaminSchilling33/zephyntosh/blob/main/modules/mac-classic/subsys/web/Kconfig).
Overview of all features: [Configuration](configuration.md#features).

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_MAC_WEB` | n | the `zweb` shell command; `mac_classic.conf` and `mac_se.conf` set it to y |
| `CONFIG_MAC_WEB_CORE` | n | protocol parser and page store (portable); selected by `CONFIG_MAC_WEB` |
| `CONFIG_MAC_WEB_PROXY_HOST` | `"10.0.0.3"` | address of the proxy: IPv4 address or, with `CONFIG_DNS_RESOLVER`, host name |
| `CONFIG_MAC_WEB_PROXY_PORT` | 8023 | TCP port of the proxy |
| `CONFIG_MAC_WEB_PAGE_BUF` | 196608 | buffer for the text of one page in bytes (192 KB) |
| `CONFIG_MAC_WEB_MAX_LINES` | 6000 | maximum lines per page; 4 bytes of RAM each |
| `CONFIG_MAC_WEB_HISTORY` | 32 | history entries for Back; about 390 bytes each |
| `CONFIG_MAC_WEB_CONNECT_TIMEOUT` | 15 | TCP connect timeout in seconds |
| `CONFIG_MAC_WEB_RESPONSE_TIMEOUT` | 75 | silent seconds after which an open connection counts as dead |
| `CONFIG_MAC_WEB_DNS_TIMEOUT` | 8 | DNS timeout for a proxy host name in seconds |

The two builds set the proxy and the DNS server like this:

| File | `CONFIG_MAC_WEB_PROXY_HOST` | `CONFIG_DNS_SERVER1` |
|---|---|---|
| `app/zephyr-mac/boards/mac_classic.conf` | `"10.0.0.3"` | `"10.0.0.1"` |
| `app/zephyr-mac/emu.conf` | `"10.0.0.1"` | `"10.0.0.1"` |

The addresses of `mac_classic.conf` are the example setup
([Network](network.md#addresses)). In `emu.conf`, 10.0.0.1 is the NAT of
Snow, which reaches the programs on Snow's host. `CONFIG_MAC_NET_DNS_SHELL` (default y
with `CONFIG_DNS_RESOLVER`) provides the `netcfg dns` command.

## Page rendering

The proxy renders the elements of a page like this:

| Element | Rendering |
|---|---|
| Heading | inverse video |
| Paragraph | wrapped to 84 columns |
| List | `*` or `1.` with a hanging indent |
| `<pre>` | as it is |
| Simple table | aligned columns; if too wide, one row per line as `a \| b \| c` |
| Image | `[IMG alt]` |
| Link | `[12]text` |
| Text input | `[n:text____]` |
| Button | `[n Search]` |
| Checkbox | `[n:X]` |
| Radio button | `(n:*)` |
| Menu | `[n:choice v]` |

Selecting a text field asks for its value. A form with a single text field
(a search box) is sent right away; in other forms, select the button.
Unicode is mapped to ASCII: quotes, dashes, accents, `EUR`, box drawing.
Other scripts become `?`.

The status bar shows the title and the position (`33-64/351 18%`), or
`loading 11/21 KB` while a page arrives. The first screen is drawn as soon
as its lines are there, and the page can be read and scrolled while the
rest loads.

<div class="grid" markdown>

![Top of the Wikipedia article 'Macintosh Classic' with its infobox as two aligned columns, for example 'CPU Motorola 68000 @ 7.8336 MHz', while the status bar shows 'loading 2/21 KB'](screenshots/web-10-wikipedia-loading.png)
/// caption
Reading while the page loads: 2 of 21 KB have arrived
///

![Page 'zephyr rtos at DuckDuckGo' with a text field containing 'zephyr rtos', a Search button, the menus 'All Regions' and 'Any Time' and three numbered results from zephyrproject.org](screenshots/web-8-search.png)
/// caption
A web search: text field, button and menus are numbered form fields
///

![End of the zweb test page with a numbered list, a table in which the cell 'Macintosh SE' is shown in inverse video, a preformatted box and the bottom line 'found in line 94 (N: next)'](screenshots/web-6-find.png)
/// caption
Find on the page: the match is highlighted
///

</div>

## The proxy

zwebproxy uses only the Python 3 standard library (its renderer is built on
`html.parser`; html2text, lxml, bs4, w3m and lynx are not needed). The
start script `tools/webproxy/zwebproxy-start.sh` starts it in the
background unless it already runs, without systemd:

```shell
# copy the proxy to ~/zwebproxy and start it there (port 8023)
tools/webproxy/zwebproxy-start.sh --install
# start it if it does not run
tools/webproxy/zwebproxy-start.sh
# watch the server log and the request log
tail -f ~/zwebproxy/zwebproxy.log ~/zwebproxy/requests.log
# debugging: render a page or a search to the terminal
python3 tools/webproxy/zwebproxy.py --render https://example.com --log ''
python3 tools/webproxy/zwebproxy.py --render "search:macintosh classic" --log ''
```

The start script reads the environment variables `ZWEB_PORT` (port),
`ZWEB_ARGS` (more options for the proxy) and `ZWEB_DIR` (directory instead
of `~/zwebproxy`).

zwebproxy has these options:

| Option | Default | Meaning |
|---|---|---|
| `--host <address>` | `0.0.0.0` | address to listen on |
| `--port <port>` | 8023 | TCP port to listen on |
| `--allow <cidr>` | private, LAN and loopback | client network that may connect; can be given several times |
| `--allow-dest <cidr>` | none | private or loopback network that pages may be fetched from |
| `--timeout <seconds>` | 20 | fetch timeout |
| `--max-bytes <n>` | 2097152 | download size cap (2 MB) |
| `--no-cookies` | off | do not keep cookies |
| `--user-agent <text>` | a Lynx-like string | User-Agent header |
| `--plain-headings` | off | underline headings instead of marking them for inverse video |
| `--log <file>` | `~/zwebproxy/requests.log` | request log; `''` for none |
| `--render <url>` | none | render one URL to the terminal and exit |
| `--cols <n>` | 84 | width for `--render` |

The proxy has these built-in pages:

| Page | Content |
|---|---|
| `about:start` | start page with a search field and a list of text-friendly sites |
| `about:help` | all keys |
| `about:test`, `about:test2` | fixed pages for the end-to-end test |
| `about:slow` | 200 lines sent in small pieces over several seconds, for the end-to-end test |

The proxy enforces these safety rules:

* Only clients from private, link-local and loopback networks may connect
  (the same list as [macterm](glossary.md#macterm)).
* Only `http:` and `https:` URLs are fetched; `file:` and everything else
  is refused.
* Destinations on loopback, private, link-local, CGNAT, multicast or
  reserved addresses are refused, so the proxy cannot be used to reach the
  PC's own services or the LAN. This is checked for every connection,
  including redirects and DNS answers, unless `--allow-dest` permits the
  network.
* Downloads are capped at 2 MB (gzip bombs included) and fetches time out.
* Each request is logged to `~/zwebproxy/requests.log`.

### Windows firewall (WSL2)

Under WSL2 with mirrored networking, the Mac reaches the proxy only with two
inbound rules for TCP port 8023: one in the Hyper-V firewall and one in
the Windows firewall. Run the following once in an administrator
PowerShell:

```powershell
New-NetFirewallHyperVRule -Name zweb-8023 -DisplayName "zweb 8023" -Direction Inbound `
  -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 8023 -Action Allow
New-NetFirewallRule -DisplayName "zweb 8023" -Direction Inbound -Protocol TCP -LocalPort 8023 `
  -Action Allow -Profile Any
```

For another port, change the number in both rules.

!!! warning "Without the rules"

    The connection from the Mac times out and `zweb` reports
    `cannot reach proxy ... firewall?` ([Messages](#messages)).

## Protocol

zweb and the proxy talk a line protocol over one TCP connection. The Mac
sends one ASCII line per request:

| Request | Meaning |
|---|---|
| `HELLO zweb/1 <cols> <rows> <maxbytes> <maxlines> <sid>` | first line of a connection; `<sid>` is the session id, or `-` for a new session |
| `GET <url>` | open a URL: `about:start`, `example.com`, `https://...` |
| `SEARCH <words>` | web search |
| `LINK <pid> <n>` | follow link `<n>` of page `<pid>`, or activate form field `<n>` |
| `SET <pid> <n> <value>` | set field `<n>`; a single text field submits its form |
| `PAGE <pid>` | send a cached page again (Back) |
| `RELOAD <pid>` | fetch the URL of the page again |
| `INFO <pid> <n>` | URL of link `<n>` |
| `QUIT` | end of the session |

The Mac sends `HELLO` and its first request in one segment, which saves a
round trip. The proxy answers each request with one of these:

| Answer | Meaning |
|---|---|
| `OK <sid> zwebproxy/0.1` | answer to `HELLO`; the session id survives reconnects |
| `P <pid> <nlines> <nlinks> <nbytes> <status>` | a page follows: a `U` line, a `T` line and `<nlines>` text lines |
| `U <final url>` | URL of the page after redirects |
| `T <title>` | title of the page |
| `A <pid> <n>` | ask for the value of field `<n>`; a label line and a line with the current value follow |
| `M <message>` | note for the bottom line |
| `X <error>` | error, for example `page expired` |

A text line has at most `<cols>` printable ASCII characters; a leading byte
0x01 marks a heading. The page body is counted, never parsed, so text lines
can look like anything. The proxy cuts pages to the Mac's `<maxbytes>` and
`<maxlines>` and adds a note at the end. A new request while a page is
loading closes the connection and reconnects with the same session id.
`PAGE` and `RELOAD` of an expired page fall back to `GET` of the URL kept
in the Mac's history.

## How it works

The protocol is a line protocol and not a telnet UI drawn by the server,
because every key press must stay local: a round trip on the Mac's WiFi
takes 0.5 to 3 s. The Mac gets the whole rendered page once and pages,
scrolls and finds text without the network. A long Wikipedia article is
about 20 KB of text, 4 times less than its gzip-compressed HTML. A telnet
UI would need a round trip and a redrawn screen per key. The proxy keeps
the state of each session (link targets, form values, cookies, a cache of
the last 24 pages), so the Mac never needs the link URLs and Back usually
does not fetch again.

The parts are:

| Part | Where |
|---|---|
| Proxy, renderer, fetcher, sessions | `tools/webproxy/zwebproxy.py` |
| Proxy unit tests | `tools/webproxy/test_zwebproxy.py` |
| Start script | `tools/webproxy/zwebproxy-start.sh` |
| Protocol parser and page store (portable C) | `modules/mac-classic/subsys/web/web_core.c`, `include/mac/web.h` |
| Its ztest suite | `tests/web/core` |
| Shell command, connection, pager, keys | `modules/mac-classic/subsys/web/web_shell.c` |
| Snow end-to-end test | `tests/e2e/snow_web.sh`, `tests/e2e/snow_web.py` |

zweb takes over the screen and the keyboard with `shell_mac_suspend()`,
like `opencode` and the games. The keys come translated and auto-repeated
from the [ADB](glossary.md#adb) input backend of
[maccon](glossary.md#maccon), redirected with `maccon_kbd_redirect()`.

macterm and the proxy use two ports (2323 and 8023). One port for both was
considered and not done: macterm starts the telnet negotiation as soon as
a client connects, so it would have to wait for a first line from every
client before it could tell zweb apart, which delays NCSA Telnet and
opencode sessions. Two firewall rules are simpler and keep the programs
independent.

### Proxy by host name

`CONFIG_MAC_WEB_PROXY_HOST` and `zweb -p <host>:<port>` take an IPv4
address or a host name. An IPv4 address never uses DNS. A name is resolved
once, asynchronously (++cmd+period++ cancels, the timeout is
`CONFIG_MAC_WEB_DNS_TIMEOUT`), and the address is kept until the proxy is
changed, so reconnects on a bad link do not look it up again.

The Zephyr DNS resolver (`CONFIG_DNS_RESOLVER`, one server, one query at a
time) costs about 29 KB of RAM; the image grows from 39.2 % to 39.9 % of
the 4 MB. The DNS server is `CONFIG_DNS_SERVER1`: the gateway in
the `mac_classic` image, the NAT of Snow in the `mac_se` emulator image
(`emu.conf`), which forwards to the resolver of Snow's host. With DHCPv4
the server of the lease is used too. `netcfg dns` shows or changes the
server at run time.

### Slow and lossy links

On the real Mac a round trip takes 0.4 to 3 s and packets get lost now and
then. zweb copes like this:

* The TCP connect timeout is 15 s (`CONFIG_MAC_WEB_CONNECT_TIMEOUT`). An
  open connection that stays silent for 75 s while zweb waits for an answer
  counts as dead (`CONFIG_MAC_WEB_RESPONSE_TIMEOUT`).
* A request that was not answered completely is sent again automatically,
  up to 4 times after 1, 2, 4 and 8 s, on a new connection with the same
  session id.
* If the page had started to arrive, zweb asks for that page again
  (`PAGE <pid>`, from the proxy's cache, with the same history entry and
  scroll position). If the proxy no longer knows it because it was
  restarted, the URL is fetched again.
* ++cmd+period++ stops at any point: DNS lookup, connect, the wait before a
  retry, or loading. Starting another request also cancels the current
  one.
* After the last retry the bottom line shows
  `cannot reach proxy ... - firewall? see docs/zweb.md` if no connection
  ever worked in this session, otherwise
  `proxy ...: <reason> - R tries again`.

<div class="grid" markdown>

![zweb slow page with the lines 'Slow line 171 of 200' to 'Slow line 200 of 200', 'END OF SLOW PAGE' and the position '173-204/204 100%' in the status bar](screenshots/web-14-reconnected.png)
/// caption
The page is complete although the proxy was killed and restarted while it
arrived
///

![Start page with the bottom line 'cannot reach proxy 10.0.0.1:59876 - firewall? see docs/zweb.md (connect error 111)'](screenshots/web-15-unreachable.png)
/// caption
No proxy on the port: the message after the last retry
///

</div>

### Size and speed

In the `mac_classic` image zweb takes about 12 KB of code and 234 KB of
RAM (192 KB page text, 23 KB line table, 12 KB history), plus about 29 KB
for the DNS resolver. The image uses 1610 KB (39.9 %) of the 4 MB.

Measured in Snow, in emulated seconds:

| Page | Time |
|---|---|
| Start page | 2 to 3 s |
| Test page, 4.8 KB | 4.5 s |
| DuckDuckGo search | 7 s |
| Wikipedia "Macintosh Classic" (351 lines, 20 KB), first screen | 6 s |
| Wikipedia "Macintosh Classic", complete | 30 s |

A full screen redraw takes about 2 s, spent in the mactext driver drawing
glyph by glyph. zweb clears rows with a block fill and draws only the
cells that are not blank.

The network in Snow manages only about 0.6 KB/s. The packet capture shows
the NAT of Snow sending bursts of 8 full-size segments of which the Mac
acknowledges about 3, then a retransmission timeout of about 3 s, while
`dayna status` counts no dropped frames. The segments get lost somewhere
between the NAT, the [DaynaPORT](glossary.md#daynaport) emulation and the
TCP stack; the cause is not investigated. macterm sees the same rate.

## Tests

The environment is described in [Development](development.md), all tests
in [Testing](testing.md).

```shell
# proxy: 40 offline tests
python3 tools/webproxy/test_zwebproxy.py
# 4 more tests with real pages: example.com, Wikipedia, DuckDuckGo, a redirect
ZWEB_LIVE=1 python3 tools/webproxy/test_zwebproxy.py
# protocol parser and page store
west build -b native_sim tests/web/core && build/zephyr/zephyr.exe
# Snow end-to-end test; --no-external skips real web pages, --wikipedia adds an article
tests/e2e/snow_web.sh
# also boot the mac_classic image in Snow and start zweb
WEB_HW=1 tests/e2e/snow_web.sh
```

`snow_web.sh` builds the `mac_se` emulator image (`emu.conf`) with the
proxy port set to a free port, starts the proxy there and drives `zweb`
with the emulated keyboard:

* Pages and keys: the start page, ++g++ with `about:test`, ++space++,
  ++b++, ++down++, ++up++, link 1, ++h++ (scroll position kept), find,
  ++end++ and the prompt of the search field.
* Real pages: a DuckDuckGo search through the form of the start page,
  `https://example.com/` with ++g++ and, with `--wikipedia`, a Wikipedia
  article.
* Leaving: ++q++, `zweb` again (last page, no network), ++esc++,
  `zweb 10.0.0.1:<port> about:test2` and ++cmd+q++.
* Recovery: the proxy is killed while `about:slow` arrives and started
  again. zweb retries, asks for the page (`PAGE`, expired on the new proxy)
  and fetches it again, which is checked in the request log of the proxy.
* No proxy: on a port where nothing listens zweb retries, ++cmd+period++
  stops the retries, ++r++ starts them again, and after the last retry the
  "cannot reach proxy ... firewall?" message appears.
* DNS (with real pages only): a proxy host name gets connected
  (`example.com:80`, which closes the connection after the `HELLO` line),
  an unknown name gives "cannot resolve", and `netcfg dns` shows 10.0.0.1.

The test writes its screenshots to `docs/screenshots/web-*.png` in the
[screenshots directory](https://github.com/benjaminSchilling33/zephyntosh/tree/main/docs/screenshots).

## Limits

!!! warning "Snow: no internet hosts that do not answer"

    In Snow, do not point zweb at an internet host and port that does not
    answer. The NAT of Snow connects to the outside world with a blocking
    5 s connect in its packet loop, and the emulated network stalls. On a
    real network this is only a connect timeout.

* The speed of `zweb` on the real Mac is not measured.
* `zweb` runs only in the Zephyr shell on the Mac screen, not in a shell on
  the serial port.
* Pages are text only: images appear as `[IMG alt]`, scripts do not run,
  and characters outside ASCII are mapped or become `?`.
* A page longer than `CONFIG_MAC_WEB_PAGE_BUF` bytes or
  `CONFIG_MAC_WEB_MAX_LINES` lines is cut, with a note at its end.
* The connection between the Mac and the proxy is not encrypted; https
  ends at the proxy.
* A full screen redraw takes about 2 s.
