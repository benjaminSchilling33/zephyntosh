//! snow-headless: a headless, scriptable front end for the Snow classic Macintosh emulator core.
//!
//! Built for automated testing of bare-metal code (a Zephyr RTOS port) on an emulated
//! Macintosh Classic / SE / Plus: SCSI hard disk images, a DaynaPORT SCSI/Link Ethernet
//! adapter on Snow's userland NAT, SCC serial capture/injection, keyboard/mouse injection,
//! PNG screenshots and a small debugger (breakpoints, step, registers, memory, disassembly,
//! instruction history). Commands come from script files, stdin and/or a TCP control port.
//! See ../README.md for the command reference.

mod keys;

use std::collections::VecDeque;
use std::fs::{self, File};
use std::io::{BufRead, BufReader, Write};
use std::net::{TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::str::FromStr;
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

use anyhow::{Context, Result, anyhow, bail};
use clap::Parser;
use log::{debug, info, warn};

use snow_core::cpu_m68k::bus::InspectView;
use snow_core::cpu_m68k::cpu::HistoryEntry;
use snow_core::cpu_m68k::disassembler::Disassembler;
use snow_core::cpu_m68k::regs::RegisterFile;
use snow_core::devices::{
    DeviceConfig, DeviceModel, EthernetConfig, EthernetLinkType, FunctionConfig, HardDiskConfig,
    NatConfig, bus_id,
};
use snow_core::emulator::comm::{Breakpoint, EmulatorCommand, EmulatorEvent, EmulatorSpeed};
use snow_core::emulator::{Emulator, MachineConfig, MouseMode};
use snow_core::keymap::{KeyEvent, Keymap};
use snow_core::mac::MacModel;
use snow_core::mac::scc::SccCh;
use snow_core::mac::serial_bridge::SerialBridgeConfig;
use snow_core::tickable::{Tickable, Ticks};

#[derive(Parser, Debug)]
#[command(version, about = "Headless scriptable Snow (classic Mac) emulator runner")]
struct Args {
    /// Macintosh ROM image (e.g. the 512 KB Macintosh Classic ROM)
    #[arg(long)]
    rom: PathBuf,
    /// Mac model (Plus, SE, SeFdhd, Classic, ...). Default: detected from the ROM checksum
    #[arg(long)]
    model: Option<String>,
    /// RAM size in MB (1, 2 or 4 for Plus/SE/Classic)
    #[arg(long, default_value_t = 4)]
    ram_mb: usize,
    /// SCSI hard disk image, raw (BlueSCSI .hda style): `[ID=]PATH`, ID defaults to 0.
    /// Repeatable. Writes go straight to the file unless --hd-copy is given.
    #[arg(long = "hd", value_name = "[ID=]PATH")]
    hd: Vec<String>,
    /// Run the hard disks from throw-away copies (in $TMPDIR) so the images stay pristine
    #[arg(long)]
    hd_copy: bool,
    /// Floppy image(s) to insert at start (repeatable)
    #[arg(long)]
    floppy: Vec<PathBuf>,
    /// Floppy drive of another type in a slot: `SLOT=400k|800k|superdrive` (repeatable). Slot 1
    /// is the internal drive selected with VIA PA4 low, 2 the external one, 3 (SE) the
    /// internal one selected with PA4 high. Drives can't be taken out.
    #[arg(long = "drive", value_name = "SLOT=TYPE")]
    drive: Vec<String>,
    /// Attach a DaynaPORT SCSI/Link Ethernet adapter at this SCSI ID (BlueSCSI uses 4)
    #[arg(long, value_name = "ID")]
    daynaport: Option<u8>,
    /// Ethernet link: `nat` (userland NAT, no root needed), `down`, or `tap:IFNAME`
    #[arg(long, default_value = "nat")]
    net: String,
    /// DaynaPORT MAC address aa:bb:cc:dd:ee:ff (default: random 00:80:19:xx:xx:xx)
    #[arg(long)]
    mac: Option<String>,
    /// NAT gateway address/prefix; the guest gets addresses after the gateway via DHCP
    #[arg(long, default_value = "10.0.0.1/8")]
    nat_net: String,
    /// Do NOT forward guest TCP/UDP addressed to the NAT gateway to the host's 127.0.0.1
    #[arg(long)]
    no_host_at_gateway: bool,
    /// Capture DaynaPORT traffic to this pcap file from the start
    #[arg(long)]
    pcap: Option<PathBuf>,
    /// SCC channel A (modem port): `tcp:PORT` or `pty` bridge. Without a bridge the output is
    /// captured by snow-headless (see --serial-log / wait-serial / serial commands)
    #[arg(long)]
    serial_a: Option<String>,
    /// SCC channel B (printer port), like --serial-a
    #[arg(long)]
    serial_b: Option<String>,
    /// Append captured (unbridged) SCC output to this file, prefixed per channel change
    #[arg(long)]
    serial_log: Option<PathBuf>,
    /// Echo captured SCC output to stderr as it arrives
    #[arg(long)]
    serial_echo: bool,
    /// Command script(s) to run, in order (one command per line, `#` comments)
    #[arg(long)]
    script: Vec<PathBuf>,
    /// Read commands from stdin (after the scripts)
    #[arg(long)]
    stdin: bool,
    /// Listen for commands on 127.0.0.1:PORT (line protocol, one reply line per command)
    #[arg(long, value_name = "PORT")]
    control: Option<u16>,
    /// Speed: `video` (real time, 60 Hz frame sync), `fast` (uncapped), `accurate` (audio sync)
    #[arg(long, default_value = "video")]
    speed: String,
    /// Quit (exit code 3) after this many emulated seconds
    #[arg(long)]
    timeout: Option<f64>,
    /// Write a screenshot here when exiting
    #[arg(long)]
    screenshot_on_exit: Option<PathBuf>,
    /// Mouse mode: `relative` (hardware emulation, safe for bare-metal guests), `absolute`
    /// (Snow patches Mac OS low-memory globals!) or `off`
    #[arg(long, default_value = "relative")]
    mouse: String,
    /// Execution breakpoint(s) set at start (hex address)
    #[arg(long = "break", value_name = "HEXADDR")]
    breakpoints: Vec<String>,
    /// Start with the CPU stopped (at the reset vector)
    #[arg(long)]
    start_stopped: bool,
    /// PRAM persistence file
    #[arg(long)]
    pram: Option<PathBuf>,
    /// Quit when the last script command finished and no other command source is open
    #[arg(long)]
    exit_after_script: bool,
}

/// Largest movement per axis that Snow's ADB mouse puts into one report (MAX_REL_MOVE in
/// core/src/mac/adb/mouse.rs). It keeps the rest for the next reports, but a button event
/// goes into the next report at once: a release sent right after a long move would arrive
/// before most of the movement. So the runner sends at most this much per mouse event.
const MOUSE_STEP: i32 = 31;
/// Emulated seconds between two mouse events (movement or button), so that each one gets a
/// report of its own, in the order of the commands. Measured with the Zephyr ADB driver on
/// the emulated SE: one report every 9 ms while the mouse has data.
const MOUSE_GAP_S: f64 = 0.02;

fn parse_hex(s: &str) -> Result<u32> {
    let t = s.trim().trim_start_matches("0x").trim_start_matches("0X").trim_start_matches('$');
    u32::from_str_radix(t, 16).with_context(|| format!("bad hex number '{}'", s))
}

fn parse_num(s: &str) -> Result<u32> {
    if s.starts_with("0x") || s.starts_with('$') {
        parse_hex(s)
    } else {
        s.parse::<u32>().with_context(|| format!("bad number '{}'", s))
    }
}

fn unescape(s: &str) -> Vec<u8> {
    let mut out = vec![];
    let b = s.as_bytes();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'\\' && i + 1 < b.len() {
            i += 1;
            match b[i] {
                b'n' => out.push(b'\n'),
                b'r' => out.push(b'\r'),
                b't' => out.push(b'\t'),
                b'e' => out.push(0x1b),
                b'\\' => out.push(b'\\'),
                b'x' if i + 2 < b.len() => {
                    if let Ok(v) = u8::from_str_radix(&s[i + 1..i + 3], 16) {
                        out.push(v);
                        i += 2;
                    }
                }
                c => {
                    out.push(b'\\');
                    out.push(c);
                }
            }
        } else {
            out.push(b[i]);
        }
        i += 1;
    }
    out
}

fn find(hay: &[u8], needle: &[u8]) -> Option<usize> {
    if needle.is_empty() {
        return Some(0);
    }
    hay.windows(needle.len()).position(|w| w == needle)
}

fn fmt_regs(r: &RegisterFile) -> String {
    let sr: u16 = r.sr.sr();
    let s = sr & 0x2000 != 0;
    let a7 = if s { r.isp } else { r.usp };
    let mut o = format!("PC={:08X} SR={:04X} USP={:08X} SSP={:08X}", r.pc, sr, r.usp, r.isp);
    for i in 0..8 {
        o += &format!(" D{}={:08X}", i, r.d[i]);
    }
    for i in 0..7 {
        o += &format!(" A{}={:08X}", i, r.a[i]);
    }
    o += &format!(" A7={:08X}", a7);
    o
}

fn disassemble(bytes: &[u8], addr: u32, max: usize) -> Vec<String> {
    let mut iter = bytes.iter().copied();
    let disasm = Disassembler::from(&mut iter, addr);
    disasm
        .take(max)
        .map(|e| format!("{:08X}  {:<20} {}", e.addr, e.raw_as_string(), e.str))
        .collect()
}

/// One command line and where its reply goes
struct Request {
    line: String,
    reply: Option<mpsc::Sender<String>>,
}

/// What the current command waits for before it replies
enum Pending {
    /// Wait until the emulated cycle count reaches this
    Cycle(Ticks),
    /// Wait until the queue of timed input events has drained
    Timed,
    /// Wait for text on a serial channel, up to a cycle deadline
    Serial { ch: usize, needle: Vec<u8>, deadline: Ticks },
    /// Wait until the CPU stopped (breakpoint), up to a wall-clock deadline
    Stopped { deadline: Instant },
    /// Wait for a status update newer than this sequence number, then do the action
    Status { seq: u64, deadline: Instant, then: Action },
    /// Wait for one emulator tick (so a queued command is processed), then do the action
    Tick { n: u32, then: Action },
}

enum Action {
    Ok,
    Regs,
    StepMore(u32),
    Mem { file: PathBuf, addr: u32, len: usize },
    Dis { file: PathBuf, addr: u32, n: usize },
    Dump { file: PathBuf, out: PathBuf, len: usize },
}

struct Frame {
    w: u16,
    h: u16,
    rgba: Vec<u8>,
    count: u64,
}

struct Runner {
    emu: Emulator,
    cmd: snow_core::emulator::comm::EmulatorCommandSender,
    events: snow_core::emulator::comm::EmulatorEventReceiver,
    frame_recv: snow_core::renderer::FrameReceiver,
    model: MacModel,
    clock: u64,
    frame: Option<Frame>,
    regs: Option<RegisterFile>,
    running: bool,
    status_seq: u64,
    history: Vec<HistoryEntry>,
    serial: [Vec<u8>; 2],
    serial_cursor: [usize; 2],
    serial_log: Option<File>,
    serial_echo: bool,
    last_serial_ch: Option<usize>,
    timed: VecDeque<(Ticks, EmulatorCommand)>,
    /// `mousedown` holds the mouse button until `mouseup`, `click`, `release-all` or `reset`
    mouse_held: bool,
    /// Earliest cycle count for the next mouse event, see MOUSE_GAP_S
    mouse_next: Ticks,
    breakpoints: Vec<Breakpoint>,
    daynaport: Option<u8>,
    floppy_slots: Vec<String>,
    tmpdir: PathBuf,
    tmpseq: u64,
    quit: Option<i32>,
}

impl Runner {
    fn cycles(&self) -> Ticks {
        self.emu.get_cycles()
    }

    fn secs_to_cycles(&self, s: f64) -> Ticks {
        (s * self.clock as f64) as Ticks
    }

    fn tmpfile(&mut self, what: &str) -> PathBuf {
        self.tmpseq += 1;
        self.tmpdir.join(format!("snow-headless-{}-{}-{}.bin", std::process::id(), what, self.tmpseq))
    }

    fn send(&self, c: EmulatorCommand) -> Result<()> {
        self.cmd.send(c).map_err(|_| anyhow!("emulator command channel closed"))
    }

    /// Handles events from the emulator core
    fn pump_events(&mut self) -> Result<()> {
        while let Ok(ev) = self.events.try_recv() {
            match ev {
                EmulatorEvent::Status(s) => {
                    if self.running && !s.running {
                        info!("CPU stopped: {}", fmt_regs(&s.regs));
                    }
                    self.running = s.running;
                    self.regs = Some(s.regs.clone());
                    self.status_seq += 1;
                }
                EmulatorEvent::SccTransmitData(ch, data) => {
                    let c = ch as usize;
                    if let Some(f) = self.serial_log.as_mut() {
                        if self.last_serial_ch != Some(c) {
                            let _ = write!(f, "\n[SCC {}] ", if c == 0 { "A" } else { "B" });
                        }
                        let _ = f.write_all(&data);
                        let _ = f.flush();
                    }
                    self.last_serial_ch = Some(c);
                    if self.serial_echo {
                        let _ = std::io::stderr().write_all(&data);
                    }
                    self.serial[c].extend_from_slice(&data);
                }
                EmulatorEvent::InstructionHistory(h) => self.history = h,
                EmulatorEvent::UserMessage(t, m) => info!("Emulator {:?}: {}", t, m),
                EmulatorEvent::SerialBridgeStatus(ch, Some(s)) => {
                    info!("Serial bridge {:?}: {}", ch, s)
                }
                other => debug!("Event: {}", other),
            }
        }
        Ok(())
    }

    fn pump_frames(&mut self) {
        let buf = self.frame_recv.lock().unwrap().take();
        if let Some(buf) = buf {
            let (w, h) = (buf.width(), buf.height());
            let count = self.frame.as_ref().map_or(0, |f| f.count) + 1;
            self.frame = Some(Frame { w, h, rgba: buf.into_inner(), count });
        }
    }

    fn pump_timed(&mut self) -> Result<()> {
        let now = self.cycles();
        while let Some((t, c)) = self.timed.front() {
            let mouse = matches!(c, EmulatorCommand::MouseUpdateRelative { .. });
            if *t > now || (mouse && now < self.mouse_next) {
                break;
            }
            let (_, c) = self.timed.pop_front().unwrap();
            // `key` and `type` end with ReleaseAllInputs, which also releases the mouse
            // button in the core: not in the middle of a drag (their own keys are up by now)
            if self.mouse_held && matches!(c, EmulatorCommand::ReleaseAllInputs) {
                continue;
            }
            if mouse {
                self.mouse_next = now + self.secs_to_cycles(MOUSE_GAP_S);
            }
            self.send(c)?;
        }
        Ok(())
    }

    /// Sends mouse events one at a time, MOUSE_GAP_S apart: at once and with the reply "ok"
    /// when there is one event and the gap since the last one has passed, else from the timed
    /// queue (the command then replies when the last event has been sent). While the CPU is
    /// stopped no emulated time passes: all events go out at once, as they did before the gap
    /// existed, and the core decides how they share the reports.
    fn mouse_events(&mut self, evs: Vec<EmulatorCommand>) -> Result<std::result::Result<String, Pending>> {
        let now = self.cycles();
        if !self.running && self.regs.is_some() {
            for c in evs {
                self.send(c)?;
            }
            return Ok(Ok("ok".into()));
        }
        if evs.len() == 1 && self.timed.is_empty() && now >= self.mouse_next {
            self.mouse_next = now + self.secs_to_cycles(MOUSE_GAP_S);
            self.send(evs.into_iter().next().unwrap())?;
            return Ok(Ok("ok".into()));
        }
        self.timed.extend(evs.into_iter().map(|c| (now, c)));
        Ok(Err(Pending::Timed))
    }

    fn screenshot(&self, path: &Path) -> Result<String> {
        let f = self.frame.as_ref().context("no frame rendered yet")?;
        let mut enc = png::Encoder::new(File::create(path)?, f.w as u32, f.h as u32);
        enc.set_color(png::ColorType::Rgba);
        enc.set_depth(png::BitDepth::Eight);
        enc.write_header()?.write_image_data(&f.rgba)?;
        Ok(format!("{}x{} frame#{} -> {}", f.w, f.h, f.count, path.display()))
    }

    fn screen_hash(&self) -> Result<String> {
        let f = self.frame.as_ref().context("no frame rendered yet")?;
        let mut h: u64 = 0xcbf29ce484222325;
        for b in &f.rgba {
            h ^= *b as u64;
            h = h.wrapping_mul(0x100000001b3);
        }
        Ok(format!("{:016x}", h))
    }

    fn key_events(&mut self, names: &str, hold_s: f64) -> Result<()> {
        let mut codes = vec![];
        for n in names.split('+') {
            codes.push(keys::by_name(n).with_context(|| format!("unknown key '{}'", n))?);
        }
        let t0 = self.cycles();
        let hold = self.secs_to_cycles(hold_s);
        for &c in &codes {
            self.timed.push_back((t0, EmulatorCommand::KeyEvent(KeyEvent::KeyDown(c, Keymap::Universal))));
        }
        for &c in codes.iter().rev() {
            self.timed.push_back((t0 + hold, EmulatorCommand::KeyEvent(KeyEvent::KeyUp(c, Keymap::Universal))));
        }
        // a little settle time after release
        self.timed.push_back((t0 + 2 * hold, EmulatorCommand::ReleaseAllInputs));
        Ok(())
    }

    fn type_text(&mut self, text: &[u8], per_key_s: f64) -> Result<()> {
        let step = self.secs_to_cycles(per_key_s);
        let mut t = self.cycles();
        for &b in text {
            let (sc, shift) = keys::char_key(b as char)
                .with_context(|| format!("can't type character {:?}", b as char))?;
            let kd = |c| EmulatorCommand::KeyEvent(KeyEvent::KeyDown(c, Keymap::Universal));
            let ku = |c| EmulatorCommand::KeyEvent(KeyEvent::KeyUp(c, Keymap::Universal));
            if shift {
                self.timed.push_back((t, kd(keys::SHIFT)));
                t += step / 2;
            }
            self.timed.push_back((t, kd(sc)));
            t += step;
            self.timed.push_back((t, ku(sc)));
            if shift {
                t += step / 2;
                self.timed.push_back((t, ku(keys::SHIFT)));
            }
            t += step;
        }
        self.timed.push_back((t, EmulatorCommand::ReleaseAllInputs));
        Ok(())
    }

    fn set_breakpoint(&mut self, bp: Breakpoint, on: bool) -> Result<()> {
        let has = self.breakpoints.contains(&bp);
        if has != on {
            self.send(EmulatorCommand::ToggleBreakpoint(bp))?;
            if on {
                self.breakpoints.push(bp);
            } else {
                self.breakpoints.retain(|b| *b != bp);
            }
        }
        Ok(())
    }

    fn bp_list(&self) -> String {
        let v: Vec<String> = self
            .breakpoints
            .iter()
            .map(|b| match b {
                Breakpoint::Execution(a) => format!("exec ${:08X}", a),
                Breakpoint::ExceptionVector(v) => format!("exception #{} (vector ${:X})", v / 4, v),
                Breakpoint::InterruptLevel(l) => format!("irq level {}", l),
                other => format!("{:?}", other),
            })
            .collect();
        format!("[{}]", v.join(", "))
    }

    fn dayna_slot(&self) -> Result<String> {
        Ok(self.daynaport.context("no DaynaPORT attached (--daynaport ID)")?.to_string())
    }

    fn floppy_slot(&self, s: &str) -> Result<String> {
        match self.floppy_slots.iter().find(|x| x.as_str() == s) {
            Some(x) => Ok(x.clone()),
            None => bail!("no floppy slot '{}' (slots: {})", s, self.floppy_slots.join(" ")),
        }
    }

    fn status_wait(&self, then: Action) -> Pending {
        Pending::Status { seq: self.status_seq, deadline: Instant::now() + Duration::from_secs(3), then }
    }

    /// Starts a command. Returns Ok(Err(pending)) if it must wait, Ok(Ok(reply)) if done.
    fn start(&mut self, line: &str) -> Result<std::result::Result<String, Pending>> {
        let line = line.trim();
        let (verb, rest) = line.split_once(char::is_whitespace).unwrap_or((line, ""));
        let rest = rest.trim();
        let a: Vec<&str> = rest.split_whitespace().collect();
        let arg = |i: usize| -> Result<&str> {
            a.get(i).copied().with_context(|| format!("'{}': missing argument {}", verb, i + 1))
        };
        let ch_of = |s: &str| -> Result<usize> {
            match s.to_ascii_lowercase().as_str() {
                "a" | "modem" => Ok(0),
                "b" | "printer" => Ok(1),
                _ => bail!("serial channel must be a or b"),
            }
        };
        let done = |s: String| Ok(Ok(s));
        match verb.to_ascii_lowercase().as_str() {
            "echo" => done(rest.to_string()),
            "wait" => {
                let s: f64 = arg(0)?.parse()?;
                Ok(Err(Pending::Cycle(self.cycles() + self.secs_to_cycles(s))))
            }
            "waitms" => {
                let s: f64 = arg(0)?.parse::<f64>()? / 1000.0;
                Ok(Err(Pending::Cycle(self.cycles() + self.secs_to_cycles(s))))
            }
            "screenshot" => done(self.screenshot(Path::new(arg(0)?))?),
            "screen-hash" => done(self.screen_hash()?),
            "key" => {
                self.key_events(arg(0)?, a.get(1).map_or(Ok(0.08), |s| s.parse())?)?;
                Ok(Err(Pending::Timed))
            }
            "keydown" | "keyup" => {
                let sc = keys::by_name(arg(0)?).with_context(|| format!("unknown key '{}'", rest))?;
                let ev = if verb.eq_ignore_ascii_case("keydown") {
                    KeyEvent::KeyDown(sc, Keymap::Universal)
                } else {
                    KeyEvent::KeyUp(sc, Keymap::Universal)
                };
                self.send(EmulatorCommand::KeyEvent(ev))?;
                done("ok".into())
            }
            "type" => {
                self.type_text(&unescape(rest), 0.04)?;
                Ok(Err(Pending::Timed))
            }
            "release-all" => {
                self.mouse_held = false;
                self.send(EmulatorCommand::ReleaseAllInputs)?;
                done("ok".into())
            }
            "mouse" => {
                // mouse DX DY  (relative)   |   mouse abs X Y
                if arg(0)? == "abs" {
                    let (x, y) = (arg(1)?.parse()?, arg(2)?.parse()?);
                    self.send(EmulatorCommand::MouseUpdateAbsolute { x, y, display: 0 })?;
                    return done("ok".into());
                }
                // `btn: None` leaves the button as it is in the core, so a move between
                // `mousedown` and `mouseup` is a drag. A move of more than MOUSE_STEP counts
                // goes out in equal parts along the straight line.
                let (dx, dy): (i16, i16) = (arg(0)?.parse()?, arg(1)?.parse()?);
                let (dx, dy) = (i32::from(dx), i32::from(dy));
                let n = (dx.abs().max(dy.abs()) + MOUSE_STEP - 1) / MOUSE_STEP;
                // The parts add up to the whole, and none is larger than MOUSE_STEP
                let part = |d: i32, i: i32| (d * i / n - d * (i - 1) / n) as i16;
                self.mouse_events(
                    (1..=n.max(1))
                        .map(|i| EmulatorCommand::MouseUpdateRelative {
                            relx: if n > 0 { part(dx, i) } else { 0 },
                            rely: if n > 0 { part(dy, i) } else { 0 },
                            btn: None,
                        })
                        .collect(),
                )
            }
            "mousedown" | "mouseup" => {
                // button held / released, no movement
                let down = verb.eq_ignore_ascii_case("mousedown");
                self.mouse_held = down;
                self.mouse_events(vec![EmulatorCommand::MouseUpdateRelative { relx: 0, rely: 0, btn: Some(down) }])
            }
            "click" => {
                self.mouse_held = false;
                let t = self.cycles().max(self.mouse_next);
                let h = self.secs_to_cycles(0.1);
                self.timed.push_back((t, EmulatorCommand::MouseUpdateRelative { relx: 0, rely: 0, btn: Some(true) }));
                self.timed.push_back((t + h, EmulatorCommand::MouseUpdateRelative { relx: 0, rely: 0, btn: Some(false) }));
                self.timed.push_back((t + 2 * h, EmulatorCommand::ReleaseAllInputs));
                Ok(Err(Pending::Timed))
            }
            "serial" => {
                let ch = ch_of(arg(0)?)?;
                let text = rest.split_once(char::is_whitespace).map_or("", |x| x.1);
                let sc = if ch == 0 { SccCh::A } else { SccCh::B };
                self.send(EmulatorCommand::SccReceiveData(sc, unescape(text)))?;
                done("ok".into())
            }
            "wait-serial" => {
                // wait-serial CH TIMEOUT_S TEXT...
                let ch = ch_of(arg(0)?)?;
                let timeout: f64 = arg(1)?.parse()?;
                let text = rest.splitn(3, char::is_whitespace).nth(2).unwrap_or("");
                let deadline = self.cycles() + self.secs_to_cycles(timeout);
                Ok(Err(Pending::Serial { ch, needle: unescape(text), deadline }))
            }
            "serial-read" => {
                let ch = ch_of(arg(0)?)?;
                let s = String::from_utf8_lossy(&self.serial[ch][self.serial_cursor[ch]..]).to_string();
                self.serial_cursor[ch] = self.serial[ch].len();
                done(format!("{:?}", s))
            }
            "serial-clear" => {
                let ch = ch_of(arg(0)?)?;
                self.serial_cursor[ch] = self.serial[ch].len();
                done("ok".into())
            }
            "run" | "continue" | "c" => {
                self.send(EmulatorCommand::Run)?;
                done("ok".into())
            }
            "stop" | "pause" => {
                self.send(EmulatorCommand::Stop)?;
                Ok(Err(self.status_wait(Action::Regs)))
            }
            "reset" => {
                // the ADB devices of the core survive a reset: no button held across it
                if std::mem::take(&mut self.mouse_held) {
                    self.send(EmulatorCommand::MouseUpdateRelative { relx: 0, rely: 0, btn: Some(false) })?;
                }
                self.send(EmulatorCommand::Reset)?;
                done("ok".into())
            }
            "step" | "s" => {
                let n = a.first().map_or(Ok(1), |s| parse_num(s))?.max(1);
                if self.running {
                    self.send(EmulatorCommand::Stop)?;
                }
                self.send(EmulatorCommand::Step)?;
                Ok(Err(self.status_wait(Action::StepMore(n - 1))))
            }
            "stepover" | "next" | "n" => {
                self.send(EmulatorCommand::StepOver)?;
                Ok(Err(Pending::Stopped { deadline: Instant::now() + Duration::from_secs(10) }))
            }
            "stepout" | "finish" => {
                self.send(EmulatorCommand::StepOut)?;
                Ok(Err(Pending::Stopped { deadline: Instant::now() + Duration::from_secs(10) }))
            }
            "regs" | "r" => {
                // While stopped the last status is current (the core sends one on stop/step)
                let r = fmt_regs(self.regs.as_ref().context("no status yet")?);
                done(if self.running { r + " (running)" } else { r })
            }
            "setpc" => {
                self.send(EmulatorCommand::CpuSetPC(parse_hex(arg(0)?)?))?;
                Ok(Err(Pending::Tick { n: 1, then: Action::Ok }))
            }
            "break" | "b" | "unbreak" | "delete" => {
                let on = matches!(verb, "break" | "b");
                let bp = Breakpoint::Execution(parse_hex(arg(0)?)?);
                self.set_breakpoint(bp, on)?;
                done(format!("breakpoints: {}", self.bp_list()))
            }
            "break-exc" | "unbreak-exc" => {
                // exception vector *number* (e.g. 2 = bus error, 3 = address error, 4 = illegal)
                let on = verb == "break-exc";
                let v = parse_num(arg(0)?)?;
                self.set_breakpoint(Breakpoint::ExceptionVector(v * 4), on)?;
                done(format!("breakpoints: {}", self.bp_list()))
            }
            "break-irq" => {
                let l = parse_num(arg(0)?)? as u8;
                self.set_breakpoint(Breakpoint::InterruptLevel(l), true)?;
                done(format!("breakpoints: {}", self.bp_list()))
            }
            "breakpoints" => done(self.bp_list()),
            "wait-stop" => {
                let t: f64 = a.first().map_or(Ok(30.0), |s| s.parse())?;
                Ok(Err(Pending::Stopped { deadline: Instant::now() + Duration::from_secs_f64(t) }))
            }
            "mem" | "x" => {
                let addr = parse_hex(arg(0)?)?;
                let len = a.get(1).map_or(Ok(64), |s| parse_num(s))? as usize;
                let file = self.tmpfile("mem");
                self.send(EmulatorCommand::MemoryExport { path: file.clone(), start: addr, len, view: InspectView::Physical })?;
                Ok(Err(Pending::Tick { n: 1, then: Action::Mem { file, addr, len } }))
            }
            "dump" => {
                let addr = parse_hex(arg(0)?)?;
                let len = parse_num(arg(1)?)? as usize;
                let out = PathBuf::from(arg(2)?);
                let file = self.tmpfile("dump");
                self.send(EmulatorCommand::MemoryExport { path: file.clone(), start: addr, len, view: InspectView::Physical })?;
                Ok(Err(Pending::Tick { n: 1, then: Action::Dump { file, out, len } }))
            }
            "dis" | "disasm" => {
                let addr = match a.first() {
                    Some(s) => parse_hex(s)?,
                    None => self.regs.as_ref().context("no status yet")?.pc,
                };
                let n = a.get(1).map_or(Ok(16), |s| parse_num(s))? as usize;
                let file = self.tmpfile("dis");
                self.send(EmulatorCommand::MemoryExport { path: file.clone(), start: addr, len: n * 10, view: InspectView::Physical })?;
                Ok(Err(Pending::Tick { n: 1, then: Action::Dis { file, addr, n } }))
            }
            "poke" => {
                let addr = parse_hex(arg(0)?)?;
                let hex: String = a[1..].concat();
                let data = (0..hex.len())
                    .step_by(2)
                    .map(|i| u8::from_str_radix(&hex[i..(i + 2).min(hex.len())], 16))
                    .collect::<std::result::Result<Vec<u8>, _>>()?;
                self.send(EmulatorCommand::InspectWrite { addr, data, phys: true })?;
                Ok(Err(Pending::Tick { n: 1, then: Action::Ok }))
            }
            "history" => match arg(0)? {
                "on" => {
                    self.send(EmulatorCommand::SetInstructionHistory(true))?;
                    done("ok".into())
                }
                "off" => {
                    self.send(EmulatorCommand::SetInstructionHistory(false))?;
                    done("ok".into())
                }
                "dump" => {
                    let mut out = String::new();
                    for e in &self.history {
                        match e {
                            HistoryEntry::Instruction(i) => {
                                let d = disassemble(&i.raw, i.pc, 1);
                                out += &format!("{} ; cyc={}\n", d.first().cloned().unwrap_or_default(), i.cycles);
                            }
                            HistoryEntry::Exception { vector, cycles } => {
                                out += &format!("--- exception vector {:#X} (#{}) cyc={}\n", vector, vector / 4, cycles)
                            }
                            HistoryEntry::Pagefault { address, write } => {
                                out += &format!("--- pagefault {:08X} write={}\n", address, write)
                            }
                        }
                    }
                    if let Some(f) = a.get(1) {
                        fs::write(f, &out)?;
                        done(format!("{} entries -> {}", self.history.len(), f))
                    } else {
                        done(out.trim_end().to_string())
                    }
                }
                _ => bail!("history on|off|dump [file]"),
            },
            "pcap" => {
                let slot = self.dayna_slot()?;
                match arg(0)? {
                    "start" => self.send(EmulatorCommand::EthernetStartCapture(bus_id::SCSI.into(), slot, PathBuf::from(arg(1)?)))?,
                    "stop" => self.send(EmulatorCommand::EthernetStopCapture(bus_id::SCSI.into(), slot))?,
                    _ => bail!("pcap start FILE | pcap stop"),
                }
                done("ok".into())
            }
            "link" => {
                let slot = self.dayna_slot()?;
                let l = parse_link(arg(0)?)?;
                self.send(EmulatorCommand::EthernetSetLink(bus_id::SCSI.into(), slot, l))?;
                done("ok".into())
            }
            // floppy [SLOT] FILE: slot 1 (default) is the internal drive selected with VIA PA4
            // low, 2 the external one, 3 (SE) the internal one selected with PA4 high
            "floppy" => {
                let (slot, file) = if a.len() >= 2 { (self.floppy_slot(arg(0)?)?, arg(1)?) } else {
                    (self.floppy_slots.first().cloned().context("no floppy drive")?, arg(0)?)
                };
                self.send(EmulatorCommand::LoadMedia(bus_id::SWIM.into(), slot, PathBuf::from(file), false))?;
                done("ok".into())
            }
            "eject" => {
                let slot = match a.first() {
                    Some(s) => self.floppy_slot(s)?,
                    None => self.floppy_slots.first().cloned().context("no floppy drive")?,
                };
                self.send(EmulatorCommand::EjectMedia(bus_id::SWIM.into(), slot))?;
                done("ok".into())
            }
            "speed" => {
                self.send(EmulatorCommand::SetSpeed(parse_speed(arg(0)?)?))?;
                done("ok".into())
            }
            "prog-key" | "interrupt" => {
                self.send(EmulatorCommand::ProgKey)?;
                done("ok".into())
            }
            "info" => {
                let f = self.frame.as_ref().map_or("none".to_string(), |f| format!("{}x{} #{}", f.w, f.h, f.count));
                done(format!(
                    "model={} cycles={} time={:.3}s running={} frame={}",
                    self.model, self.cycles(), self.cycles() as f64 / self.clock as f64, self.running, f
                ))
            }
            "quit" | "exit" | "q" => {
                self.quit = Some(a.first().map_or(Ok(0), |s| s.parse())?);
                done("bye".into())
            }
            "" => done(String::new()),
            v => bail!("unknown command '{}'", v),
        }
    }

    /// Checks whether a pending command has completed. Some(reply) when done.
    fn poll_pending(&mut self, p: &mut Pending) -> Result<Option<String>> {
        Ok(match p {
            Pending::Cycle(c) => (self.cycles() >= *c).then(|| "ok".to_string()),
            Pending::Timed => self.timed.is_empty().then(|| "ok".to_string()),
            Pending::Serial { ch, needle, deadline } => {
                let ch = *ch;
                let hay = &self.serial[ch][self.serial_cursor[ch]..];
                if let Some(pos) = find(hay, needle) {
                    self.serial_cursor[ch] += pos + needle.len();
                    Some("ok".into())
                } else if self.cycles() >= *deadline {
                    bail!("timeout waiting for serial text {:?}", String::from_utf8_lossy(needle))
                } else {
                    None
                }
            }
            Pending::Stopped { deadline } => {
                if !self.running && self.regs.is_some() {
                    Some(fmt_regs(self.regs.as_ref().unwrap()))
                } else if Instant::now() >= *deadline {
                    bail!("timeout waiting for the CPU to stop")
                } else {
                    None
                }
            }
            Pending::Status { seq, deadline, then } => {
                if self.status_seq > *seq {
                    let then = std::mem::replace(then, Action::Ok);
                    return self.finish(then, p);
                } else if Instant::now() >= *deadline {
                    bail!("timeout waiting for emulator status")
                } else {
                    None
                }
            }
            Pending::Tick { n, then } => {
                if *n > 0 {
                    *n -= 1;
                    None
                } else {
                    let then = std::mem::replace(then, Action::Ok);
                    return self.finish(then, p);
                }
            }
        })
    }

    fn finish(&mut self, then: Action, p: &mut Pending) -> Result<Option<String>> {
        Ok(Some(match then {
            Action::Ok => "ok".into(),
            Action::Regs => fmt_regs(self.regs.as_ref().context("no status yet")?),
            Action::StepMore(0) => fmt_regs(self.regs.as_ref().context("no status yet")?),
            Action::StepMore(n) => {
                self.send(EmulatorCommand::Step)?;
                *p = self.status_wait(Action::StepMore(n - 1));
                return Ok(None);
            }
            Action::Mem { file, addr, len } => {
                let data = fs::read(&file).context("memory export failed")?;
                let _ = fs::remove_file(&file);
                let mut o = String::new();
                for (i, chunk) in data[..len.min(data.len())].chunks(16).enumerate() {
                    let hex: Vec<String> = chunk.iter().map(|b| format!("{:02X}", b)).collect();
                    let asc: String = chunk.iter().map(|&b| if (0x20..0x7f).contains(&b) { b as char } else { '.' }).collect();
                    o += &format!("{:08X}: {:<48} {}\n", addr as usize + i * 16, hex.join(" "), asc);
                }
                o.trim_end().to_string()
            }
            Action::Dump { file, out, len } => {
                fs::rename(&file, &out).or_else(|_| fs::copy(&file, &out).map(|_| ()))?;
                let _ = fs::remove_file(&file);
                format!("{} bytes -> {}", len, out.display())
            }
            Action::Dis { file, addr, n } => {
                let data = fs::read(&file).context("memory export failed")?;
                let _ = fs::remove_file(&file);
                disassemble(&data, addr, n).join("\n")
            }
        }))
    }
}

fn parse_speed(s: &str) -> Result<EmulatorSpeed> {
    Ok(match s.to_ascii_lowercase().as_str() {
        "video" | "realtime" => EmulatorSpeed::Video,
        "fast" | "uncapped" => EmulatorSpeed::Uncapped,
        "accurate" => EmulatorSpeed::Accurate,
        "dynamic" => EmulatorSpeed::Dynamic,
        x if x.starts_with("ff") => EmulatorSpeed::FastForward(x[2..].parse()?),
        _ => bail!("speed: video | fast | accurate | dynamic | ffN"),
    })
}

fn parse_drive(s: &str) -> Result<DeviceModel> {
    Ok(match s.to_ascii_lowercase().as_str() {
        "400k" => DeviceModel::Mac400KDrive,
        "800k" => DeviceModel::Mac800KDrive,
        "superdrive" => DeviceModel::MacSuperDrive,
        _ => bail!("drive type must be 400k, 800k or superdrive"),
    })
}

fn parse_link(s: &str) -> Result<EthernetLinkType> {
    Ok(match s {
        "nat" => EthernetLinkType::NAT,
        "down" => EthernetLinkType::Down,
        t if t.starts_with("tap:") => EthernetLinkType::TapBridge(t[4..].to_string()),
        _ => bail!("link: nat | down | tap:IFNAME"),
    })
}

fn parse_serial(s: &str) -> Result<SerialBridgeConfig> {
    Ok(match s {
        "pty" => SerialBridgeConfig::Pty,
        t if t.starts_with("tcp:") => SerialBridgeConfig::Tcp(t[4..].parse()?),
        _ => bail!("serial bridge: tcp:PORT | pty"),
    })
}

fn spawn_line_reader<R: BufRead + Send + 'static>(
    src: R,
    tx: mpsc::Sender<Request>,
    mut out: Box<dyn Write + Send>,
    name: String,
) {
    thread::spawn(move || {
        for line in src.lines() {
            let Ok(line) = line else { break };
            let (rtx, rrx) = mpsc::channel();
            if tx.send(Request { line, reply: Some(rtx) }).is_err() {
                break;
            }
            let Ok(reply) = rrx.recv() else { break };
            if writeln!(out, "{}", reply).and_then(|_| out.flush()).is_err() {
                break;
            }
        }
        debug!("{}: closed", name);
    });
}

fn main() -> Result<()> {
    env_logger::Builder::from_env(env_logger::Env::default().default_filter_or("info")).init();
    let args = Args::parse();

    let rom = fs::read(&args.rom).with_context(|| format!("reading ROM {}", args.rom.display()))?;
    let model = match &args.model {
        Some(m) => MacModel::from_str(m).map_err(|_| anyhow!("unknown model '{}'", m))?,
        None => MacModel::detect_from_rom(&rom).context(
            "ROM not recognised (unknown checksum); pass --model Classic|SE|Plus to force",
        )?,
    };
    if !model.is_valid_rom(&rom) {
        warn!("ROM checksum is not a known {} ROM; continuing anyway", model);
    }
    let clock: u64 = match model {
        MacModel::Early128K | MacModel::Early512K | MacModel::Early512Ke | MacModel::Plus
        | MacModel::SE | MacModel::SeFdhd | MacModel::Classic => 7_833_600,
        _ => {
            warn!("wait timings assume 15.6672 MHz for {}", model);
            15_667_200
        }
    };

    let tmpdir = std::env::var_os("TMPDIR").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("/tmp"));

    // Devices
    let mut devices = vec![];
    for spec in &args.hd {
        let (id, path) = match spec.split_once('=') {
            Some((i, p)) if i.len() <= 1 => (i.parse::<u8>()?, PathBuf::from(p)),
            _ => (0, PathBuf::from(spec)),
        };
        if !path.is_file() {
            bail!("hard disk image {} not found", path.display());
        }
        let path = if args.hd_copy {
            let copy = tmpdir.join(format!("snow-headless-{}-hd{}.img", std::process::id(), id));
            fs::copy(&path, &copy)?;
            info!("SCSI {}: using throw-away copy {}", id, copy.display());
            copy
        } else {
            fs::canonicalize(&path)?
        };
        devices.push(DeviceConfig {
            bus: bus_id::SCSI.into(),
            slot: id.to_string(),
            model: Some(DeviceModel::ScsiHardDisk),
            rom: None,
            function: FunctionConfig::HardDisk(HardDiskConfig { media: Some(path) }),
        });
    }
    for spec in &args.drive {
        let (slot, kind) = spec.split_once('=').context("--drive SLOT=TYPE")?;
        devices.push(DeviceConfig {
            bus: bus_id::SWIM.into(),
            slot: slot.to_string(),
            model: Some(parse_drive(kind)?),
            rom: None,
            function: FunctionConfig::Floppy,
        });
    }
    if let Some(id) = args.daynaport {
        let mac = match &args.mac {
            Some(m) => {
                let v = m.split(':').map(|x| u8::from_str_radix(x, 16)).collect::<std::result::Result<Vec<_>, _>>()?;
                Some(<[u8; 6]>::try_from(v.as_slice()).map_err(|_| anyhow!("bad MAC address"))?)
            }
            None => None,
        };
        devices.push(DeviceConfig {
            bus: bus_id::SCSI.into(),
            slot: id.to_string(),
            model: Some(DeviceModel::DaynaPortScsiLink),
            rom: None,
            function: FunctionConfig::Ethernet(EthernetConfig { mac, link: parse_link(&args.net)? }),
        });
    }

    let mut nat = NatConfig::default();
    {
        let (ip, pfx) = args.nat_net.split_once('/').unwrap_or((&args.nat_net, "8"));
        let ip: std::net::Ipv4Addr = ip.parse()?;
        nat.gateway = ip.octets();
        nat.prefix_len = pfx.parse()?;
        nat.host_at_gateway = !args.no_host_at_gateway;
        nat.check()?;
    }

    let machine = MachineConfig {
        model,
        rom: &rom,
        extension_rom: None,
        ram_size: Some(args.ram_mb * 1024 * 1024),
        mouse_mode: match args.mouse.as_str() {
            "absolute" => MouseMode::Absolute,
            "off" => MouseMode::Disabled,
            _ => MouseMode::RelativeHw,
        },
        pmmu_enabled: false,
        fpu_enabled: false,
        nat,
    };
    let (mut emu, displays, refused) = Emulator::new(&machine, devices)?;
    for r in &refused {
        warn!("device refused: {} #{}: {}", r.config.bus, r.config.slot, r.reason);
    }
    if !refused.is_empty() {
        bail!("some devices were refused");
    }
    if let Some(p) = &args.pram {
        emu.persist_pram(p);
    }
    let frame_recv = displays.into_iter().next().context("no display")?.receiver;
    let cmd = emu.create_cmd_sender();
    let events = emu.create_event_recv();

    let floppy_slots: Vec<String> = model
        .buses()
        .iter()
        .filter(|b| b.id == bus_id::SWIM)
        .flat_map(|b| b.slots.iter().map(|s| s.id.clone()))
        .collect();

    let mut r = Runner {
        emu,
        cmd,
        events,
        frame_recv,
        model,
        clock,
        frame: None,
        regs: None,
        running: false,
        status_seq: 0,
        history: vec![],
        serial: [vec![], vec![]],
        serial_cursor: [0, 0],
        serial_log: match &args.serial_log {
            Some(p) => Some(File::options().create(true).append(true).open(p)?),
            None => None,
        },
        serial_echo: args.serial_echo,
        last_serial_ch: None,
        timed: VecDeque::new(),
        mouse_held: false,
        mouse_next: 0,
        breakpoints: vec![],
        daynaport: args.daynaport,
        floppy_slots,
        tmpdir,
        tmpseq: 0,
        quit: None,
    };

    for (i, f) in args.floppy.iter().enumerate() {
        let slot = r.floppy_slots.get(i).cloned().context("not enough floppy drives")?;
        r.send(EmulatorCommand::LoadMedia(bus_id::SWIM.into(), slot, fs::canonicalize(f)?, false))?;
    }
    for (ch, spec) in [(SccCh::A, &args.serial_a), (SccCh::B, &args.serial_b)] {
        if let Some(s) = spec {
            r.send(EmulatorCommand::SerialBridgeEnable(ch, parse_serial(s)?))?;
        }
    }
    if let Some(p) = &args.pcap {
        r.send(EmulatorCommand::EthernetStartCapture(bus_id::SCSI.into(), r.dayna_slot()?, p.clone()))?;
    }
    for b in &args.breakpoints {
        r.set_breakpoint(Breakpoint::Execution(parse_hex(b)?), true)?;
    }
    r.send(EmulatorCommand::SetSpeed(parse_speed(&args.speed)?))?;
    if !args.start_stopped {
        r.send(EmulatorCommand::Run)?;
    }

    // Command sources
    let mut script: VecDeque<String> = VecDeque::new();
    for s in &args.script {
        for l in fs::read_to_string(s).with_context(|| format!("reading script {}", s.display()))?.lines() {
            let l = l.trim();
            if !l.is_empty() && !l.starts_with('#') {
                script.push_back(l.to_string());
            }
        }
    }
    let (tx, rx) = mpsc::channel::<Request>();
    if args.stdin {
        spawn_line_reader(BufReader::new(std::io::stdin()), tx.clone(), Box::new(std::io::stdout()), "stdin".into());
    }
    let interactive = args.stdin || args.control.is_some();
    if let Some(port) = args.control {
        let listener = TcpListener::bind(("127.0.0.1", port)).with_context(|| format!("binding control port {}", port))?;
        info!("control port listening on 127.0.0.1:{}", port);
        let tx = tx.clone();
        thread::spawn(move || {
            for conn in listener.incoming().flatten() {
                let conn: TcpStream = conn;
                let Ok(w) = conn.try_clone() else { continue };
                spawn_line_reader(BufReader::new(conn), tx.clone(), Box::new(w), "control".into());
            }
        });
    }
    drop(tx);

    let timeout_cycles = args.timeout.map(|t| r.secs_to_cycles(t));
    let mut current: Option<(String, Option<mpsc::Sender<String>>, Pending)> = None;
    let mut script_done_reported = false;
    let mut exit_code = 0;
    let mut chan_open = true;

    loop {
        // Run the machine a slice (Snow batches 10000 CPU steps per tick; sleeps 100 ms when stopped)
        match r.emu.tick(1, ()) {
            Ok(0) => break,
            Ok(_) => (),
            Err(e) => bail!("emulator error: {:#}", e),
        }
        r.pump_frames();
        r.pump_events()?;
        r.pump_timed()?;

        if let Some(t) = timeout_cycles
            && r.cycles() >= t
        {
            warn!("timeout after {:.2} emulated seconds", args.timeout.unwrap());
            exit_code = 3;
            break;
        }

        // Advance the current command
        if let Some((line, reply, mut p)) = current.take() {
            match r.poll_pending(&mut p) {
                Ok(None) => current = Some((line, reply, p)),
                Ok(Some(msg)) => respond(&line, reply, Ok(msg), &mut exit_code, false),
                Err(e) => respond(&line, reply, Err(e), &mut exit_code, false),
            }
        }
        // Start new commands (possibly several that complete immediately)
        while current.is_none() && r.quit.is_none() {
            let (line, reply) = if let Some(l) = script.pop_front() {
                (l, None)
            } else if chan_open {
                match rx.try_recv() {
                    Ok(req) => (req.line, req.reply),
                    Err(mpsc::TryRecvError::Empty) => break,
                    Err(mpsc::TryRecvError::Disconnected) => {
                        chan_open = false;
                        break;
                    }
                }
            } else {
                break;
            };
            if reply.is_none() {
                info!("script> {}", line);
            }
            match r.start(&line) {
                Ok(Ok(msg)) => respond(&line, reply, Ok(msg), &mut exit_code, false),
                Ok(Err(p)) => current = Some((line, reply, p)),
                Err(e) => respond(&line, reply, Err(e), &mut exit_code, false),
            }
        }
        if r.quit.is_some() {
            break;
        }
        if current.is_none() && script.is_empty() && !script_done_reported && !args.script.is_empty() {
            script_done_reported = true;
            info!("script finished");
            if args.exit_after_script && !interactive {
                break;
            }
        }
    }

    if let Some(p) = &args.screenshot_on_exit {
        match r.screenshot(p) {
            Ok(m) => info!("screenshot: {}", m),
            Err(e) => warn!("screenshot on exit failed: {:#}", e),
        }
    }
    let _ = r.send(EmulatorCommand::Quit);
    let _ = r.emu.tick(1, ());
    let code = r.quit.unwrap_or(exit_code);
    info!("exiting with code {}", code);
    std::process::exit(code);
}

/// Sends a reply to its requester, or logs it for script commands. A failing script command
/// sets exit code 1 (the run continues; use `quit` in scripts to stop).
fn respond(line: &str, reply: Option<mpsc::Sender<String>>, res: Result<String>, exit_code: &mut i32, _quiet: bool) {
    let text = match &res {
        Ok(m) if m.is_empty() => "ok".to_string(),
        Ok(m) => m.clone(),
        Err(e) => format!("error: {:#}", e),
    };
    match reply {
        Some(tx) => {
            let _ = tx.send(format!("{}\n.", text));
        }
        None => {
            if res.is_err() {
                *exit_code = 1;
                warn!("script `{}`: {}", line, text);
            } else {
                info!("script `{}`: {}", line, text);
            }
        }
    }
}
