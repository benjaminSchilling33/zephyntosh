#!/usr/bin/env python3
"""macterm - a telnet bridge that lets a vintage computer (e.g. a Macintosh
Classic running NCSA Telnet over MacTCP) talk to opencode.

Every prompt is executed with `opencode run --format json` against the shared
opencode background service; the JSON event stream is rendered as plain 7-bit
ASCII, word-wrapped for an 80x24 VT100-class terminal.

Telnet is unencrypted, so by default only private/LAN addresses may connect.
Set MACTERM_PASSWORD to additionally require a password.
"""

import argparse
import asyncio
import ipaddress
import json
import os
import shutil
import textwrap
import unicodedata

# ---------------------------------------------------------------- telnet ---
IAC, DONT, DO, WONT, WILL, SB, SE, IP, AO, BRK = 255, 254, 253, 252, 251, 250, 240, 244, 245, 243
OPT_ECHO, OPT_SGA = 1, 3

DEFAULT_ALLOW = [
    "127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16",
    "169.254.0.0/16", "::1/128", "fe80::/10", "fc00::/7",
]

# ------------------------------------------------------------- to ASCII ---
ASCII_MAP = {
    "‘": "'", "’": "'", "‚": "'", "‛": "'",
    "“": '"', "”": '"', "„": '"', "«": '"', "»": '"',
    "‐": "-", "‑": "-", "‒": "-", "–": "-", "—": "--",
    "―": "--", "−": "-", "…": "...", "•": "*", "·": "*",
    "●": "*", "○": "o", "▪": "*", "‣": ">", "⁃": "-",
    "→": "->", "←": "<-", "↑": "^", "↓": "v", "⇒": "=>",
    "↔": "<->", "✓": "[x]", "✔": "[x]", "✗": "[ ]", "✘": "[ ]",
    "✅": "[x]", "❌": "[!]", "⚠": "(!)", " ": " ", " ": " ",
    "​": "", "‍": "", "️": "", "×": "x", "≤": "<=",
    "≥": ">=", "≠": "!=", "≈": "~=", "±": "+/-", "°": " deg",
    "©": "(c)", "®": "(R)", "™": "(TM)", "€": "EUR", "£": "GBP",
    "ß": "ss", "æ": "ae", "Æ": "AE", "œ": "oe", "ø": "o", "Ø": "O",
    "\t": "    ",
}


def to_ascii(s: str) -> str:
    out = []
    for ch in s:
        if ch in ASCII_MAP:
            out.append(ASCII_MAP[ch])
            continue
        o = ord(ch)
        if ch == "\n" or 32 <= o < 127:
            out.append(ch)
            continue
        if 0x2500 <= o <= 0x257F:  # box drawing
            name = unicodedata.name(ch, "")
            out.append("|" if "VERTICAL" in name and "HORIZONTAL" not in name
                       else "-" if "HORIZONTAL" in name and "VERTICAL" not in name else "+")
            continue
        if o < 32 or o == 127:
            continue  # drop control chars / escape sequences' ESC
        decomposed = unicodedata.normalize("NFKD", ch).encode("ascii", "ignore").decode()
        if decomposed:
            out.append(decomposed)
        elif unicodedata.category(ch).startswith("S") and o > 0x2000:
            continue  # emoji / pictographs: drop
        else:
            out.append("?")
    return "".join(out)


def wrap(text: str, width: int) -> list[str]:
    lines = []
    for raw in to_ascii(text).split("\n"):
        raw = raw.rstrip()
        if len(raw) <= width:
            lines.append(raw)
            continue
        indent = len(raw) - len(raw.lstrip(" "))
        stripped = raw.lstrip(" ")
        bullet = ""
        for b in ("- ", "* ", "+ "):
            if stripped.startswith(b):
                bullet = b
        if not bullet:
            num = stripped.split(" ", 1)[0]
            if num[:-1].isdigit() and num[-1:] in ".)":
                bullet = num + " "
        sub = " " * (indent + len(bullet))
        wrapped = textwrap.wrap(raw, width=width, subsequent_indent=sub,
                                break_long_words=True, break_on_hyphens=False,
                                drop_whitespace=True)
        lines.extend(wrapped or [""])
    return lines


# --------------------------------------------------------------- session ---
class Client:
    def __init__(self, reader, writer, args):
        self.r, self.w, self.args = reader, writer, args
        self.width, self.rows = args.width, args.rows
        self.paging = args.page
        self.auto = args.auto
        self.thinking = False
        self.verbose = False
        self.model = args.model
        self.agent = args.agent
        self.cwd = os.path.abspath(args.dir)
        self.session = None
        self.lines = asyncio.Queue()
        self.cancel = asyncio.Event()
        self.closed = False
        self._buf = bytearray()
        self._opts_sent = set()
        self._line_count = 0
        self._skip_rest = False

    # --- low level output ---
    async def raw(self, data: bytes):
        if self.closed:
            return
        try:
            self.w.write(data)
            await self.w.drain()
        except (ConnectionError, OSError):
            self.closed = True

    async def send_opt(self, cmd, opt):
        if (cmd, opt) in self._opts_sent:
            return
        self._opts_sent.add((cmd, opt))
        await self.raw(bytes([IAC, cmd, opt]))

    async def say(self, text: str = "", *, page=True):
        for line in wrap(text, self.width):
            if self._skip_rest:
                return
            await self.raw(line.encode("ascii", "replace") + b"\r\n")
            self._line_count += 1
            if page and self.paging and self._line_count >= self.rows - 1:
                await self.raw(b"-- more: Return=next  q=skip --")
                ans = await self.lines.get()
                await self.raw(b"\r\n")
                self._line_count = 0
                if ans is None or ans.strip().lower().startswith("q"):
                    self._skip_rest = True

    def reset_pager(self):
        self._line_count = 0
        self._skip_rest = False

    # --- input: telnet parsing, runs as its own task ---
    async def reader_task(self):
        state, sb = "data", False
        try:
            while True:
                chunk = await self.r.read(1024)
                if not chunk:
                    break
                for b in chunk:
                    if state == "iac":
                        if b in (DO, DONT, WILL, WONT):
                            cmd, state = b, "opt"
                            continue
                        if b == SB:
                            sb, state = True, "data"
                            continue
                        if b == SE:
                            sb, state = False, "data"
                            continue
                        if b in (IP, BRK, AO):
                            self.cancel.set()
                        elif b == IAC and not sb:
                            pass  # escaped 0xFF: ignore, not ASCII
                        state = "data"
                        continue
                    if state == "opt":
                        state = "data"
                        await self.negotiate(cmd, b)
                        continue
                    if b == IAC:
                        state = "iac"
                        continue
                    if sb:
                        continue
                    await self.feed(b)
        except (ConnectionError, OSError):
            pass
        self.closed = True
        self.cancel.set()
        await self.lines.put(None)

    async def negotiate(self, cmd, opt):
        if cmd == DO:
            if opt == OPT_SGA or (opt == OPT_ECHO and self.args.server_echo):
                await self.send_opt(WILL, opt)
            else:
                await self.send_opt(WONT, opt)
        elif cmd == WILL:
            if opt == OPT_SGA:
                await self.send_opt(DO, opt)
            else:
                await self.send_opt(DONT, opt)

    async def feed(self, b):
        echo = self.args.server_echo
        if b == 3:  # Ctrl-C
            self.cancel.set()
            self._buf.clear()
            if echo:
                await self.raw(b"^C\r\n")
            await self.lines.put("")
            return
        if b in (8, 127):
            if self._buf:
                self._buf.pop()
                if echo:
                    await self.raw(b"\b \b")
            return
        if b == 21:  # Ctrl-U: kill line
            if echo:
                await self.raw(b"\b \b" * len(self._buf))
            self._buf.clear()
            return
        if b in (13, 10):
            if b == 10 and getattr(self, "_last_cr", False):
                self._last_cr = False
                return  # CR LF -> one line
            self._last_cr = b == 13
            try:
                line = self._buf.decode("utf-8")
            except UnicodeDecodeError:
                line = self._buf.decode(self.args.charset, errors="replace")
            self._buf.clear()
            if echo:
                await self.raw(b"\r\n")
            await self.lines.put(line)
            return
        self._last_cr = False
        if b == 0:
            return
        if 32 <= b < 127 or b >= 128:
            self._buf.append(b)
            if echo:
                await self.raw(bytes([b]))

    async def readline(self, prompt: str):
        await self.raw(prompt.encode())
        return await self.lines.get()

    # --- main loop ---
    async def run(self):
        reader = asyncio.create_task(self.reader_task())
        await self.send_opt(WILL, OPT_SGA)
        if self.args.server_echo:
            await self.send_opt(WILL, OPT_ECHO)
        try:
            pw = os.environ.get("MACTERM_PASSWORD")
            if pw:
                got = await self.readline("Password: ")
                if got is None or got.strip() != pw:
                    await self.say("Access denied.")
                    return
            await self.banner()
            while not self.closed:
                self.reset_pager()
                line = await self.readline("\r\n> ")
                if line is None:
                    break
                line = line.strip()
                if not line:
                    continue
                if line.startswith("/"):
                    if not await self.command(line):
                        break
                else:
                    await self.prompt(line)
        finally:
            reader.cancel()
            try:
                self.w.close()
            except Exception:
                pass

    async def banner(self):
        await self.say("=" * min(self.width, 60))
        await self.say("  opencode via macterm  -  /help for commands")
        await self.say(f"  dir: {self.cwd}")
        await self.say(f"  permissions: {'auto-approve' if self.auto else 'non-interactive (asks are denied)'}")
        await self.say("=" * min(self.width, 60))

    async def command(self, line: str) -> bool:
        cmd, _, arg = line.partition(" ")
        cmd, arg = cmd.lower(), arg.strip()
        if cmd in ("/quit", "/exit", "/bye"):
            await self.say("Bye.")
            return False
        if cmd in ("/help", "/?"):
            await self.say(HELP)
        elif cmd == "/new":
            self.session = None
            await self.say("Next prompt starts a new session.")
        elif cmd == "/status":
            await self.say(f"session : {self.session or '(new)'}")
            await self.say(f"dir     : {self.cwd}")
            await self.say(f"model   : {self.model or '(default)'}")
            await self.say(f"agent   : {self.agent or '(default)'}")
            await self.say(f"auto    : {'on' if self.auto else 'off'}")
            await self.say(f"screen  : {self.width}x{self.rows}, paging {'on' if self.paging else 'off'}")
        elif cmd == "/sessions":
            await self.list_sessions(arg)
        elif cmd == "/resume":
            await self.resume(arg)
        elif cmd == "/model":
            self.model = arg or None
            await self.say(f"model: {self.model or '(default)'}")
        elif cmd == "/agent":
            self.agent = arg or None
            await self.say(f"agent: {self.agent or '(default)'}")
        elif cmd == "/auto":
            self.auto = self.toggle(arg, self.auto)
            await self.say(f"auto-approve permissions: {'on' if self.auto else 'off'}")
        elif cmd == "/think":
            self.thinking = self.toggle(arg, self.thinking)
            await self.say(f"show thinking: {'on' if self.thinking else 'off'}")
        elif cmd == "/verbose":
            self.verbose = self.toggle(arg, self.verbose)
            await self.say(f"show tool output: {'on' if self.verbose else 'off'}")
        elif cmd == "/page":
            self.paging = self.toggle(arg, self.paging)
            await self.say(f"paging: {'on' if self.paging else 'off'}")
        elif cmd in ("/width", "/rows"):
            try:
                n = int(arg)
                assert 20 <= n <= 250
            except (ValueError, AssertionError):
                await self.say("Give a number between 20 and 250.")
                return True
            if cmd == "/width":
                self.width = n
            else:
                self.rows = n
            await self.say(f"screen: {self.width}x{self.rows}")
        elif cmd == "/cd":
            path = os.path.abspath(os.path.join(self.cwd, os.path.expanduser(arg or "~")))
            if os.path.isdir(path):
                self.cwd = path
                self.session = None
                await self.say(f"dir: {self.cwd}  (new session on next prompt)")
            else:
                await self.say(f"No such directory: {path}")
        else:
            await self.say(f"Unknown command {cmd}. Try /help")
        return True

    @staticmethod
    def toggle(arg, cur):
        a = arg.lower()
        if a in ("on", "1", "yes", "true"):
            return True
        if a in ("off", "0", "no", "false"):
            return False
        return not cur

    async def opencode_json(self, *argv):
        proc = await asyncio.create_subprocess_exec(
            self.args.opencode, *argv, cwd=self.cwd,
            stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
        out, err = await proc.communicate()
        if proc.returncode != 0:
            raise RuntimeError(err.decode(errors="replace").strip() or "opencode failed")
        return json.loads(out)

    async def fetch_sessions(self):
        data = await self.opencode_json("api", "get", "/api/session")
        items = [s for s in data.get("data", []) if not s.get("parentID")]
        items.sort(key=lambda s: s.get("time", {}).get("updated", 0), reverse=True)
        return items

    async def list_sessions(self, arg):
        try:
            items = await self.fetch_sessions()
        except Exception as e:  # noqa: BLE001
            await self.say(f"error: {e}")
            return
        n = int(arg) if arg.isdigit() else 10
        self._session_cache = items[:n]
        if not items:
            await self.say("No sessions.")
        for i, s in enumerate(self._session_cache, 1):
            title = s.get("title") or "(untitled)"
            mark = "*" if s["id"] == self.session else " "
            await self.say(f"{mark}{i:2}. {title[: self.width - 6]}")
        await self.say("Use /resume <number> or /resume <session-id>.")

    async def resume(self, arg):
        if not arg:
            await self.say("Usage: /resume <number|session-id|last>")
            return
        try:
            if arg.startswith("ses_"):
                sid = arg
            else:
                items = getattr(self, "_session_cache", None) or await self.fetch_sessions()
                idx = 0 if arg == "last" else int(arg) - 1
                s = items[idx]
                sid = s["id"]
                d = (s.get("location") or {}).get("directory")
                if d and os.path.isdir(d):
                    self.cwd = d
        except (ValueError, IndexError):
            await self.say("No such session.")
            return
        except Exception as e:  # noqa: BLE001
            await self.say(f"error: {e}")
            return
        self.session = sid
        await self.say(f"Resumed {sid}  (dir {self.cwd})")

    # --- run one prompt ---
    async def prompt(self, text: str):
        argv = ["run", "--format", "json"]
        if self.session:
            argv += ["--session", self.session]
        if self.model:
            argv += ["--model", self.model]
        if self.agent:
            argv += ["--agent", self.agent]
        if self.auto:
            argv.append("--auto")
        if self.thinking:
            argv.append("--thinking")
        argv += ["--", text]
        self.cancel.clear()
        proc = await asyncio.create_subprocess_exec(
            self.args.opencode, *argv, cwd=self.cwd,
            stdin=asyncio.subprocess.DEVNULL,
            stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE,
            limit=64 * 1024 * 1024)
        await self.say("")
        out_task = asyncio.create_task(self.pump(proc))
        cancel_task = asyncio.create_task(self.cancel.wait())
        err_task = asyncio.create_task(proc.stderr.read())
        done, _ = await asyncio.wait({out_task, cancel_task}, return_when=asyncio.FIRST_COMPLETED)
        if cancel_task in done and not out_task.done():
            proc.terminate()
            try:
                await asyncio.wait_for(proc.wait(), 5)
            except asyncio.TimeoutError:
                proc.kill()
            out_task.cancel()
            self._skip_rest = False
            await self.say("[cancelled]")
        cancel_task.cancel()
        await proc.wait()
        err = (await err_task).decode(errors="replace").strip()
        if proc.returncode not in (0, None) and not self.cancel.is_set():
            await self.say(f"[opencode exited {proc.returncode}]")
            if err:
                await self.say(err[-1500:])
        # drain stray empty lines caused by ^C
        while not self.lines.empty():
            nxt = self.lines.get_nowait()
            if nxt:
                await self.lines.put(nxt)
                break

    async def pump(self, proc):
        while True:
            raw = await proc.stdout.readline()
            if not raw:
                return
            try:
                ev = json.loads(raw)
            except json.JSONDecodeError:
                await self.say(raw.decode(errors="replace").rstrip())
                continue
            await self.render(ev)

    async def render(self, ev):
        if ev.get("sessionID") and not self.session:
            self.session = ev["sessionID"]
        t = ev.get("type")
        part = ev.get("part") or {}
        if t == "text":
            await self.say(part.get("text", ""))
            await self.say("")
        elif t == "reasoning":
            txt = part.get("text", "").strip()
            if txt:
                await self.say("(thinking) " + txt)
                await self.say("")
        elif t == "tool_use":
            await self.render_tool(part)
        elif t in ("step_start", "step_finish"):
            if t == "step_finish" and part.get("reason") not in ("tool-calls", "stop", None):
                await self.say(f"[step ended: {part.get('reason')}]")
        elif t == "error":
            err = ev.get("error") or part
            msg = err.get("message") if isinstance(err, dict) else str(err)
            if isinstance(err, dict) and not msg:
                msg = (err.get("data") or {}).get("message") or json.dumps(err)[:500]
            await self.say(f"[error] {msg}")
        else:
            await self.say(f"[{t}]")

    async def render_tool(self, part):
        tool = part.get("tool", "tool")
        st = part.get("state") or {}
        inp = st.get("input") or {}
        if "command" in inp:
            desc = "$ " + str(inp["command"])
        elif "filePath" in inp or "path" in inp:
            desc = str(inp.get("filePath") or inp.get("path"))
        elif "pattern" in inp:
            desc = str(inp["pattern"])
        elif "url" in inp:
            desc = str(inp["url"])
        elif "description" in inp:
            desc = str(inp["description"])
        else:
            desc = json.dumps(inp)[:200]
        desc = desc.replace("\n", " ")
        if len(desc) > self.width * 2:
            desc = desc[: self.width * 2 - 3] + "..."
        status = st.get("status", "")
        flag = "" if status == "completed" else f" ({status})"
        await self.say(f"[{tool}]{flag} {desc}")
        if status == "error" and st.get("error"):
            await self.say("  ! " + str(st["error"])[:400])
        elif self.verbose and st.get("output"):
            lines = str(st["output"]).rstrip().split("\n")
            shown = lines[:12]
            for ln in shown:
                await self.say("  | " + ln)
            if len(lines) > len(shown):
                await self.say(f"  | ... ({len(lines) - len(shown)} more lines)")


HELP = """Type a prompt and press Return. Ctrl-C cancels a running reply.
/new              start a new session
/sessions [n]     list recent sessions
/resume <n|id|last> continue a session
/status           show current settings
/model <p/m#var>  set model (empty = default)
/agent <name>     set agent (empty = default)
/auto [on|off]    auto-approve tool permissions
/verbose [on|off] show tool output
/think [on|off]   show model thinking
/page [on|off]    pause every screenful
/width N /rows N  terminal size (default 80x24)
/cd <dir>         change project directory
/quit             disconnect"""


# ---------------------------------------------------------------- server ---
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=2323)
    ap.add_argument("--allow", action="append", metavar="CIDR",
                    help="allowed client network (repeatable; default: private ranges)")
    ap.add_argument("--dir", default=os.getcwd(), help="initial project directory")
    ap.add_argument("--model", help="model, e.g. provider/model#variant")
    ap.add_argument("--agent")
    ap.add_argument("--auto", action="store_true", help="auto-approve permissions by default")
    ap.add_argument("--width", type=int, default=80)
    ap.add_argument("--rows", type=int, default=24)
    ap.add_argument("--page", action="store_true", help="enable --more-- paging by default")
    ap.add_argument("--server-echo", action="store_true",
                    help="server echoes typed characters (use if the client does not echo locally)")
    ap.add_argument("--charset", default="mac_roman",
                    help="client's 8-bit charset for non-ASCII input (default: mac_roman)")
    ap.add_argument("--opencode", default=shutil.which("opencode") or "opencode")
    args = ap.parse_args()
    nets = [ipaddress.ip_network(c, strict=False) for c in (args.allow or DEFAULT_ALLOW)]

    async def handle(reader, writer):
        peer = writer.get_extra_info("peername") or ("?",)
        try:
            addr = ipaddress.ip_address(peer[0])
            if addr.version == 6 and addr.ipv4_mapped:
                addr = addr.ipv4_mapped
            ok = any(addr in n for n in nets if n.version == addr.version)
        except ValueError:
            ok = False
        if not ok:
            print(f"rejected {peer[0]}", flush=True)
            writer.close()
            return
        print(f"connect {peer[0]}", flush=True)
        await Client(reader, writer, args).run()
        print(f"disconnect {peer[0]}", flush=True)

    async def serve():
        server = await asyncio.start_server(handle, args.host, args.port)
        print(f"macterm listening on {args.host}:{args.port}, dir {args.dir}", flush=True)
        async with server:
            await server.serve_forever()

    try:
        asyncio.run(serve())
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
