#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Sampling CPU profiler for Zephyr on the compact Mac in snow-headless.

Snow keeps the last 10,000 executed instructions with their cycle cost
(`history on` / `history dump`). This tool stops the guest N times, dumps
that history, maps every PC to an ELF symbol and splits the cycles into
interrupt context (exception entry .. matching RTE), busy thread context
and the idle loop. Snow executes STOP as a NOP, so the idle thread spins in
idle()/arch_cpu_idle(); those cycles count as idle. The emulated time of a
window comes from the system tick: the cycles between the first and last
entry into the tick ISR (via_t1_isr, 120 Hz) of a window are
(entries - 1) / 120 s long.

Output: IRQ / busy / idle shares of the CPU, cycles per call and calls per
second of the main handlers, the top functions in interrupt context (self
and inclusive, call stacks are tracked from JSR/BSR/RTS and are best
effort) and which callers use libgcc helpers (__udivdi3, __mulsi3...).

    . tools/env.sh
    snow-headless ... --control 5890 &          # boot an image first
    tools/snow_irqprof.py --elf build/x/zephyr/zephyr.elf --port 5890
    tools/snow_irqprof.py --elf ... --setup "keydown a" --teardown "keyup a"
    tools/snow_irqprof.py --elf ... --reanalyse DIR   # dumps kept with --keep
"""
import argparse
import bisect
import collections
import glob
import os
import re
import subprocess
import sys
import tempfile

CPU_HZ = 7833600
TICK_HZ = 120
TICK_ISR = "via_t1_isr"
IDLE_FUNCS = ("idle", "arch_cpu_idle")
HANDLERS = ("z_m68k_exc_entry_async", "via_isr", "via_t1_isr", "sys_clock_announce_locked",
            "z_timer_expiration_handler", "poll_timer_expired", "step_timer_expired", "sr_isr",
            "mac_entropy_add_timing", "z_impl_k_timer_start", "z_impl_k_timer_stop",
            "z_add_timeout", "kick", "fold_locked", "z_time_slice")
INSN = re.compile(r"^([0-9A-F]{8})\s+([0-9A-F]+)\s+(.*?)\s*; cyc=(\d+)$")
EXC = re.compile(r"^--- exception vector (0x[0-9A-F]+) \(#(\d+)\) cyc=(\d+)$")


def snow_client():
    here = os.path.dirname(os.path.abspath(__file__))
    cands = [os.environ.get("SNOW_SCRIPTS", ""),
             os.path.join(os.environ.get("ZEPHYR_ON_MAC", os.path.join(here, "..")), "emu", "scripts"),
             os.path.join(os.path.dirname(os.environ.get("SNOW_HEADLESS", "/nonexistent/x")),
                          "..", "scripts")]
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "snowctl.py")):
            sys.path.insert(0, c)
            break
    from snowctl import Snow  # noqa: E402
    return Snow


def load_syms(elf):
    out = subprocess.run(["m68k-zephyr-elf-nm", "-n", elf], capture_output=True, text=True,
                         check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3 and p[1] in "tTwW":
            addrs.append(int(p[0], 16))
            names.append(p[2])
    return addrs, names


def is_helper(fn):
    return fn.startswith("__") or fn in ("memset", "memcpy", "L6")


class Prof:
    def __init__(self, syms):
        self.addrs, self.names = syms
        self.starts = set(self.addrs)
        self.tick_addr = (self.addrs[self.names.index(TICK_ISR)]
                          if TICK_ISR in self.names else None)
        self.total = self.irq = 0
        self.self_c = collections.Counter()
        self.incl_c = collections.Counter()
        self.thread_c = collections.Counter()
        self.calls = collections.Counter()
        self.lib_callers = collections.Counter()
        self.vec_n = collections.Counter()
        self.complete = collections.Counter()
        self.complete_c = collections.Counter()
        self.span_ticks = self.span_irq = self.span_busy = 0

    def sym(self, pc):
        i = bisect.bisect_right(self.addrs, pc) - 1
        return self.names[i] if i >= 0 else "?"

    def window(self, text):
        ents = []
        for line in text.splitlines():
            m = INSN.match(line)
            if m:
                ents.append(("i", int(m.group(1), 16), m.group(3), int(m.group(4))))
                continue
            m = EXC.match(line)
            if m:
                ents.append(("e", int(m.group(2)), None, int(m.group(3))))
        # start at the first exception so that the context is known
        start = next((k for k, e in enumerate(ents) if e[0] == "e"), None)
        if start is None:
            return
        ctx = []    # (vector, total at entry, call depth at entry)
        calls = []  # call stack (function names), best effort
        ticks = []  # (irq, busy) cycles of this window at each tick ISR entry
        w_irq = w_busy = 0
        for kind, a, dis, cost in ents[start:]:
            self.total += cost
            if kind == "e":
                if 24 <= a <= 47:  # autovectors, spurious and TRAPs
                    ctx.append((a, self.total - cost, len(calls)))
                    self.vec_n[a] += 1
                    self.irq += cost
                    w_irq += cost
                    self.self_c["<exception entry>"] += cost
                continue
            fn = self.sym(a)
            op = dis.split()[0].upper() if dis else ""
            if a == self.tick_addr:
                ticks.append((w_irq, w_busy))
            if ctx:
                if a in self.starts:
                    self.calls[fn] += 1
                w_irq += cost
                self.irq += cost
                self.self_c[fn] += cost
                inner = calls[ctx[0][2]:]
                for c in set(inner) | {fn}:
                    self.incl_c[c] += cost
                if is_helper(fn):
                    callers = [c for c in inner if not is_helper(c)]
                    self.lib_callers[(fn, callers[-1] if callers else "?")] += cost
            elif fn not in IDLE_FUNCS:
                w_busy += cost
                self.thread_c[fn] += cost
            if op.startswith(("JSR", "BSR")):
                calls.append(fn)
            elif op.startswith("RTS"):
                if calls:
                    calls.pop()
            elif op.startswith("RTE") and ctx:
                v, t0, depth = ctx.pop()
                del calls[depth:]
                self.complete[v] += 1
                self.complete_c[v] += self.total - t0
        if len(ticks) >= 2:
            self.span_ticks += len(ticks) - 1
            self.span_irq += ticks[-1][0] - ticks[0][0]
            self.span_busy += ticks[-1][1] - ticks[0][1]

    def report(self, top=30):
        irq = max(self.irq, 1)
        n = max(sum(self.vec_n.values()), 1)
        if self.span_ticks:
            wall = self.span_ticks * CPU_HZ / TICK_HZ
            print(f"over {self.span_ticks} tick periods "
                  f"({self.span_ticks * 1000 / TICK_HZ:.0f} ms emulated): "
                  f"IRQ {100 * self.span_irq / wall:.1f} %, "
                  f"thread busy {100 * self.span_busy / wall:.1f} %, "
                  f"idle {100 - 100 * (self.span_irq + self.span_busy) / wall:.1f} %")
        else:
            print("no window with two tick interrupts: CPU shares unknown")
        print("\nvector  entries  avg cycles per complete entry (incl. nested)")
        for v in sorted(self.vec_n):
            avg = self.complete_c[v] / self.complete[v] if self.complete[v] else 0
            print(f"  #{v:<4} {self.vec_n[v]:7d}  {avg:8.0f}")
        if self.span_ticks and self.calls[TICK_ISR]:
            per_s = TICK_HZ / self.calls[TICK_ISR]
            print("\nhandler                      cycles/call    calls/s   %CPU")
            for fn in HANDLERS:
                if self.calls[fn]:
                    cps = self.calls[fn] * per_s
                    cyc = self.incl_c[fn] / self.calls[fn]
                    print(f"  {fn:28s} {cyc:9.0f} {cps:10.1f} {100 * cyc * cps / CPU_HZ:6.2f}")
        print("\nIRQ self cycles (% of IRQ time, cycles per interrupt entry):")
        for fn, c in self.self_c.most_common(top):
            print(f"  {100 * c / irq:6.2f} % {c / n:8.0f}  {fn}")
        print("\nIRQ inclusive cycles:")
        for fn, c in self.incl_c.most_common(top):
            print(f"  {100 * c / irq:6.2f} % {c / n:8.0f}  {fn}")
        print("\nlibgcc/libc helpers in IRQ context, by caller:")
        for (fn, c), v in self.lib_callers.most_common(15):
            print(f"  {100 * v / irq:6.2f} % {v / n:8.0f}  {fn} <- {c}")
        tb = max(sum(self.thread_c.values()), 1)
        print("\nbusy thread context (% of busy thread cycles):")
        for fn, c in self.thread_c.most_common(15):
            print(f"  {100 * c / tb:6.2f} %  {fn}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--elf", required=True)
    ap.add_argument("--port", type=int, default=5890, help="snow-headless control port")
    ap.add_argument("--samples", type=int, default=60)
    ap.add_argument("--gap-ms", type=int, default=37, help="emulated time between samples")
    ap.add_argument("--setup", action="append", default=[], help="snow command before sampling")
    ap.add_argument("--teardown", action="append", default=[], help="snow command afterwards")
    ap.add_argument("--keep", help="directory for the raw history dumps")
    ap.add_argument("--reanalyse", metavar="DIR", help="analyse dumps kept with --keep")
    ap.add_argument("--top", type=int, default=30)
    a = ap.parse_args()
    p = Prof(load_syms(a.elf))
    if a.reanalyse:
        for f in sorted(glob.glob(os.path.join(a.reanalyse, "h*.txt"))):
            p.window(open(f).read())
        p.report(a.top)
        return
    s = snow_client()(a.port)
    for c in a.setup:
        s.cmd(c)
    tmp = os.path.abspath(a.keep) if a.keep else tempfile.mkdtemp(prefix="irqprof-")
    os.makedirs(tmp, exist_ok=True)
    s.cmd("history on")
    for i in range(a.samples):
        # vary the gap a little so that samples do not lock to the tick phase
        s.cmd(f"waitms {a.gap_ms + (i * 7) % 23}")
        s.cmd("stop")
        f = os.path.join(tmp, f"h{i}.txt")
        s.cmd(f"history dump {f}")
        s.cmd("run")
        p.window(open(f).read())
    s.cmd("history off")
    for c in a.teardown:
        s.cmd(c)
    p.report(a.top)


if __name__ == "__main__":
    main()
