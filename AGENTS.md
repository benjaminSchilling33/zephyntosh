# AGENTS.md

For a coding agent that has been asked to get this repository running or to
add a feature to it. The file gives the shortest working path for both and
links to the pages with the details. People read
[CONTRIBUTING.md](CONTRIBUTING.md).

Zephyntosh runs the Zephyr RTOS on a compact Macintosh (Classic and SE:
68000 at 7.83 MHz, 4 MB of RAM, 512 × 342 pixels in 1 bit). The repository
is a west manifest and one Zephyr module. You will work in the Snow
emulator; the real Mac is with the user.

| Path | Content |
|---|---|
| `app/zephyr-mac/` | the image: Kconfig fragments and a trivial `main()`, no feature code |
| `modules/mac-classic/` | the module: `boards/`, `soc/`, `drivers/`, `subsys/` (features), `lib/`, `include/`, `loader/` (ZBoot, disk image builder) |
| `samples/` | small images that the tests boot |
| `tests/` | ztest suites (`tests/<area>/<name>`), Snow tests (`tests/e2e/`, `tests/boot/`) |
| `host/macterm/`, `tools/webproxy/` | the programs on the PC that `opencode` and `zweb` talk to |
| `emu/` | the Snow runner (`snow-headless`), its start scripts and control client |
| `tools/` | `env.sh`, documentation check, OTA upload, profiler |
| `zephyr/patches/` | m68k arch patches that `west patch apply` commits onto Zephyr |
| `docs/`, `zensical.toml` | the documentation site |

## Get it running

Check first what is already there. Most of the time the workspace exists
and you only need steps 3 and 5.

```shell
ls ../zephyr/west.yml                        # a west workspace around this checkout
git -C ../zephyr log --oneline -7            # six commits "arch: m68k: ..." on top
ls "$ZEPHYR_SDK_INSTALL_DIR/gnu/m68k-zephyr-elf/bin/m68k-zephyr-elf-gcc"
ls emu/bin/snow-headless emu/roms/           # or $SNOW_HEADLESS, $ZOM_ROM_DIR
```

1. **Workspace.** The checkout must sit inside a west workspace, next to
   `zephyr/`. From a plain clone, in the directory above it:

    ```shell
    west init -l <checkout>
    west update && west patch apply
    pip install -r zephyr/scripts/requirements.txt -r <checkout>/tools/requirements.txt
    ```

   Without a clone, `west init -m <repository URL> --mr main <ws>` creates
   the checkout as `<ws>/zephyr-on-mac`; the documentation uses that name.
   Details: [West workspace](docs/development.md#west-workspace).

2. **Toolchain.** The official Zephyr SDK has no m68k toolchain. Download
   the pre-release named in
   [The m68k toolchain](docs/requirements.md#the-m68k-toolchain), extract it
   and point `ZEPHYR_SDK_INSTALL_DIR` at it. The host must be Linux x86_64.

3. **Build.** In every new shell, from the repository root:

    ```shell
    export ZEPHYR_SDK_INSTALL_DIR=<sdk-dir>
    . tools/env.sh
    west build -p -b mac_se app/zephyr-mac -d build/se -- -DEXTRA_CONF_FILE=emu.conf
    west build -p -b mac_classic app/zephyr-mac -d build/hw -- -DEXTRA_CONF_FILE=release.conf
    ```

   `mac_se` with `emu.conf` is the image for Snow, `mac_classic` with
   `release.conf` the one for the real Mac. Each build ends with
   `build/<dir>/zephyr/zephyr-mac.hda`, a bootable SCSI disk image.

4. **Emulator.** `emu/setup-snow.sh` builds `emu/bin/snow-headless` (needs
   rustup and network access; about 14 minutes). Snow also needs a
   Macintosh SE FDHD ROM as `emu/roms/rom-mac_se_fdhd.bin`. You cannot
   download one: if it is missing, ask the user for it
   ([ROM](docs/emulator.md#rom)).

5. **Boot it and look.** This boots the image at full speed, types a
   command and saves the screen:

    ```shell
    printf 'wait 25\ntype kernel uptime\\n\nwait 2\nscreenshot /tmp/boot.png\n' > /tmp/boot.snow
    HD_ID=1 HD_COPY=1 CONTROL= SPEED=fast emu/run-snow.sh build/se/zephyr/zephyr-mac.hda \
        --script /tmp/boot.snow --exit-after-script
    ```

   Read `/tmp/boot.png`: it shows the ZEPHYR banner, the prompt `mac:~$` and
   the uptime. `$ZOM_LOGS/serial.log` (default `build/logs/`) has the same
   boot text; `printk()` always goes there. Without `--script` and with the
   control port (default 5555) you drive a running emulator with
   `emu/scripts/snowctl.py "type help\n" "screenshot /tmp/s.png"`
   ([control commands](docs/emulator.md#control-commands)).

When something is missing, the following still works, so say what you could
not run instead of stopping:

| Missing | Still works |
|---|---|
| ROM or `snow-headless` | both builds; `west twister -T tests -p native_sim/native/64`; `west build -b native_sim app/zephyr-mac -d build/native` (the terminal on your own terminal) |
| `gcc-multilib` | everything except the 32-bit `native_sim` platform |
| QEMU host tools | everything except the `qemu_m68k` platform |
| `opencode` on `PATH` | everything except `tests/e2e/snow_maccon_e2e.sh` with prompts |

Common failures:

| Symptom | Cause and fix |
|---|---|
| build stops with `mac68k: ... lacks the m68k arch fixes` | the patches are gone, usually after a plain `west update`: run `west patch apply` |
| `env.sh: set ZEPHYR_SDK_INSTALL_DIR ...` or CMake finds no toolchain | step 2, or `tools/env.sh` not sourced in this shell |
| `west init` fails with a hint about `ZEPHYR_BASE` | another workspace is in the environment: `unset ZEPHYR_BASE` |
| `image too big for a 992 KiB slot` | the image outgrew its slot ([Boot and ZBoot](docs/boot.md#the-disk-image)): switch a feature off or shrink tables |
| a build in a git worktree ignores your change | it built the module of the main checkout: [Builds from a git worktree](docs/development.md#builds-from-a-git-worktree) |
| black or garbled screen, no prompt | read `serial.log`; a fatal error prints its dump there and on the screen |

**The real Mac.** You cannot test on it. Hand the user
`build/hw/zephyr/zephyr-mac.hda` and the steps of
[Hardware setup](docs/hardware.md). The `mac_classic` image has a static
example address (`10.0.0.14`); the user's own addresses come from a
fragment of theirs that is added to the build
([Addresses](docs/network.md#addresses)). Do not write real addresses into
tracked files.

## Add a feature

Read [Repository layout](docs/layout.md#where-new-code-goes) and
[Design](docs/design.md) first; the design page lists what the project
decided against, and why.

**Where the code goes.** Hardware access is a driver in
`modules/mac-classic/drivers/`. Something the user sees (a shell command, a
service) is a subsystem in `modules/mac-classic/subsys/<name>/` with its own
Kconfig option that builds nothing when off. Portable code shared by
several parts goes to `modules/mac-classic/lib/`. `app/` gets only the
option that switches the feature on.

**A new shell command or full-screen program.** Copy the structure of
`modules/mac-classic/subsys/games/pong/` and follow
[Adding a full-screen program](docs/development.md#adding-a-full-screen-program).
The files a complete feature touches:

| File | Change |
|---|---|
| `modules/mac-classic/subsys/<name>/` | `Kconfig`, `CMakeLists.txt`, `<name>_core.c` (logic without OS calls), `<name>_draw.c`, `<name>_shell.c` |
| `modules/mac-classic/Kconfig`, `modules/mac-classic/CMakeLists.txt` | `rsource` and `add_subdirectory()` |
| `app/zephyr-mac/boards/mac_classic.conf`, `mac_se.conf` | the option, in the "features" section of both |
| `tests/<area>/<name>/` | ztest suite of the core for native_sim and QEMU |
| `tests/e2e/snow_<name>.sh`, `snow_<name>.py` | boots the image in Snow, types, checks state and screen |
| `docs/<name>.md`, `zensical.toml` (`nav`) | the page of the feature |
| `docs/shell-commands.md`, `docs/configuration.md`, `docs/testing.md` | the command, the options, the tests |
| `docs/index.md`, `README.md`, `docs/hardware.md` | the feature lists, and the status "emulator only" until the user has run it on the real Mac |

The APIs for the screen, the keyboard and the hardware are listed in
[Module and drivers](docs/module.md#apis-for-applications).

**The machine sets the limits.** Check them before you design:

* A plain 68000: no FPU, no unaligned word or long access (address error),
  32-bit multiplies and all divisions are library calls. Use fixed point,
  tables and shifts in inner loops and interrupt handlers, and build
  drawing code with `-O2`.
* The frame buffer is at `0x3FA700`, 64 bytes per row, 1 = black. A
  full-screen copy costs about 50 ms: draw only what changed.
* Memory: Zephyr owns `0x400` to `0x3EFFFF` for code, data, stacks and
  heap, and the image must fit a 992 KiB slot. State the static RAM a
  feature needs in its page.
* The system tick is 120 Hz. The shell thread has 8 KB of stack; large
  buffers are static.
* The network is one SCSI device polled over programmed I/O: slow, and it
  blocks other SCSI traffic while it runs.

**Find out what the image does.** Snow has no GDB stub. Use `printk()` (it
reaches `serial.log` even while a program owns the screen), screenshots,
and memory reads by symbol: the features export a small state struct (for
example `zdemo_state`) that the tests locate with `nm` and read with the
control command `mem`. `break-exc 3` stops on an address error,
`history dump` shows the last instructions, and `tools/snow_irqprof.py`
gives a CPU profile ([Emulator](docs/emulator.md#control-commands)).

**Snow tests.** Control commands cost emulated time, so never count frames
between two commands; measure with the clock of the emulated Mac and stop
at a breakpoint when the moment matters
([Timing in the test scripts](docs/testing.md#timing-in-the-test-scripts)).
Give each emulator its own control port to run tests side by side, and
never start a test macterm on port 2323.

## Test and report

Run what covers the change ([Testing](docs/testing.md)):

```shell
west twister -T tests -p native_sim -p native_sim/native/64 -p qemu_m68k/qemu_virt_m68k_m68000
tests/boot/test_boot.sh
tests/e2e/snow_<feature>.sh
python3 tools/webproxy/test_zwebproxy.py
```

* A change must build for `mac_classic` and `mac_se`. The two board files
  in `app/zephyr-mac/boards/` differ only in their network block; keep it
  that way.
* The Snow tests write `build/` and rewrite pictures in `docs/screenshots/`.
  Commit a rewritten picture only when the change is meant to alter it;
  otherwise run `git checkout -- docs/screenshots`.
* A test that depends on timing can fail on a loaded host. Run it again
  alone before you change firmware because of it.
* In your report, list what you ran, what failed, and what you did not run
  and why. A pass in Snow is not a result on the real Mac: say "emulator",
  and leave "real Mac" to the user.

## Documentation

A change in behaviour, a command, an option or a figure goes into the page
that owns it, in the same commit. The style rules are in
[CONTRIBUTING.md](CONTRIBUTING.md#documentation-style). Check with:

```shell
python3 -I tools/check_docs.py --orphans
zensical build --clean
```

* State only what was measured or run, and where: "real Mac", "emulator" or
  "not evaluated" ([Requirements](docs/requirements.md)).
* One place per fact: commands in `docs/shell-commands.md`, options in the
  page of their feature, terms in `docs/glossary.md`.
* `site/` and `.cache/` are build output and stay out of git.

## Rules

* Never run a plain `west update`: it drops the m68k arch patches. Run
  `west update && west patch apply`, or name the module
  (`west update fatfs`).
* Do not change the pinned Zephyr revision in `west.yml` or the files in
  `zephyr/patches/` as a side effect of another task.
* Licence: Apache-2.0 with an SPDX header in every source file. Do not copy
  code from GPL sources into this repository; GPL work lives in a
  repository of its own.
* Never commit ROMs, disk images, WAD files, SDKs, build output,
  credentials, real network addresses, host names of private machines or
  paths of a local machine.
* Commit subjects have the form `area: sub: what changed`, in lower case
  and without a full stop; the areas are listed in
  [CONTRIBUTING.md](CONTRIBUTING.md#commits). One topic per commit; the body
  says why and what was tested.
* Do not push, publish or open pull requests unless the user asks for it.
