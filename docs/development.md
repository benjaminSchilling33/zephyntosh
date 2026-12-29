---
title: "Development environment"
description: "How to build Zephyntosh: the west workspace and the m68k arch patches, the build environment, builds for the real Mac and for Snow, worktree builds, the samples, how to add a full-screen program and how to build this site."
---

# Development environment

This page shows how to build Zephyntosh: the west workspace, the build
environment, the builds for the real Mac and for the emulator, and the
samples. It is the one place for these steps; other pages link here. The
test commands are in [Testing](testing.md), the rules for contributions in
[CONTRIBUTING.md](https://github.com/benjaminSchilling33/zephyntosh/blob/main/CONTRIBUTING.md).

You need a Linux x86_64 host, the `m68k-zephyr-elf` toolchain (it is not
part of the official Zephyr SDK), Python 3 with west and Zephyr's Python
requirements, and, for the emulator, `snow-headless` and a Macintosh SE
FDHD ROM that you supply yourself. The versions this page was tested with,
and where to get each item, are in
[Requirements](requirements.md#to-build-it).

## West workspace

This repository is the west manifest and a Zephyr module
(`zephyr/module.yml` points at `modules/mac-classic`). Zephyr is the tree
of the unmerged m68k RFC
([zephyr#114672](https://github.com/zephyrproject-rtos/zephyr/issues/114672)):
[dmvo/zephyr](https://github.com/dmvo/zephyr) at the tag
`m68k-rfc-tested-v5`, pinned by its commit in
[`west.yml`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/west.yml).
The only modules that the manifest imports are picolibc, zcbor, mcuboot
(for MCUmgr) and fatfs.

1. Create the workspace:

    ```shell
    west init -m https://github.com/benjaminSchilling33/zephyntosh --mr main zephyr-on-mac-ws
    cd zephyr-on-mac-ws
    west update
    ```

2. Apply the m68k arch patches:

    ```shell
    west patch apply
    ```

3. Install the Python packages. Zephyr's own list comes first; the second
   list holds what the tools and tests of this repository need on top
   (pexpect, smpmgr, smpclient and others):

    ```shell
    pip install -r zephyr/scripts/requirements.txt
    pip install -r zephyr-on-mac/tools/requirements.txt
    ```

You should see six commits with the subject prefix `arch: m68k:` on top of
the `zephyr` checkout:

```shell
git -C zephyr log --oneline -7
```

The workspace then has the following layout:

```text
zephyr-on-mac-ws/
├── zephyr-on-mac/        this repository (manifest and module)
├── zephyr/               dmvo/zephyr m68k-rfc-tested-v5 with the arch patches
├── modules/lib/picolibc, modules/lib/zcbor, modules/fs/fatfs
└── bootloader/mcuboot    (bootutil for MCUmgr image management)
```

The project and its GitHub repository are named Zephyntosh (`zephyntosh`).
The checkout inside the workspace is named `zephyr-on-mac`, because
`west.yml` says `self: path: zephyr-on-mac`; the commands, scripts and
environment variables use that name.

### The m68k arch patches

The [patches in `zephyr/patches/`](patches.md) fix the m68k arch for a real
68000. `west patch apply` commits them onto the `zephyr` checkout with
`git am`.

!!! warning "Never run a plain `west update`"

    `west update` checks out the pinned commit again and so drops the
    patches. In a working workspace, always run
    `west update && west patch apply`.

To fetch only a new module, name it, for example `west update fatfs`.
`west patch clean` resets the `zephyr` tree. If the patches are missing,
the build stops with the message `mac68k: ... lacks the m68k arch fixes
... run 'west patch apply'`.

## Environment

Source `tools/env.sh` in every shell:

```shell
cd zephyr-on-mac-ws/zephyr-on-mac
export ZEPHYR_SDK_INSTALL_DIR=<sdk-dir>
export ZOM_VENV=<venv-dir>
. tools/env.sh
```

`<sdk-dir>` is the directory of the SDK with the m68k toolchain
([The m68k toolchain](requirements.md#the-m68k-toolchain)). `<venv-dir>` is
a Python venv with west; the variable is optional.

The following table lists the variables that `tools/env.sh` reads and sets.

| Variable | Default | Meaning |
|---|---|---|
| `ZEPHYR_ON_MAC` | this repository | repository root |
| `ZEPHYR_BASE` | `$ZEPHYR_ON_MAC/../zephyr` | Zephyr tree |
| `ZEPHYR_SDK_INSTALL_DIR` | required | SDK with `m68k-zephyr-elf` |
| `ZOM_VENV` | unset | Python venv that `env.sh` activates |
| `SNOW_HEADLESS` | `emu/bin/snow-headless` | the emulator runner |
| `ZOM_ROM_DIR` | `emu/roms` | Mac ROMs |
| `ZOM_LOGS` | `build/logs` | logs of the tests |

## Building

The application is
[`app/zephyr-mac`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/app/zephyr-mac):
the Zephyr shell on the Mac screen with `opencode`, `zweb`, the games, the
demo, OTA updates and the floppy driver.

=== "The real Mac"

    The `mac_classic` image has a static IPv4 address and expects macterm
    and zwebproxy on the PC ([Network](network.md#addresses)). Build the
    image for the SD card with the fragment `release.conf`:

    ```shell
    west build -p -b mac_classic app/zephyr-mac -d build/hw -- -DEXTRA_CONF_FILE=release.conf
    ```

    `release.conf` switches on `CONFIG_ETH_DAYNAPORT_CHECK_CRC`: the driver
    checks the CRC32 that the DaynaPORT appends to each received frame.
    That costs CPU time, but a frame damaged on the SCSI bus is dropped
    before it reaches TCP or an OTA upload. Development builds leave it
    out.

    Then copy `build/hw/zephyr/zephyr-mac.hda` to the SD card
    ([Hardware setup](hardware.md#sd-card)).

=== "Snow"

    The `mac_se` emulator image uses DHCP from Snow's NAT and expects
    macterm and zwebproxy on the host:

    ```shell
    west build -p -b mac_se app/zephyr-mac -d build/se -- -DEXTRA_CONF_FILE=emu.conf
    ```

    Then boot `build/se/zephyr/zephyr-mac.hda` in Snow
    ([Emulator](emulator.md#running)).

You should see the build end with the files of the following table in
`build/<dir>/zephyr/`. Every build for `mac_classic` or `mac_se` writes
them.

| File | Content |
|---|---|
| `zephyr-mac.hda` | bootable SCSI disk image of 2 MiB: partition map, ZBoot, two image slots ([Boot and ZBoot](boot.md#the-disk-image)) |
| `zephyr-ota.bin` | the same image in MCUboot format, for network updates ([OTA updates](ota.md)) |
| `zboot.bin`, `zephyr-image.bin` | the loader and the raw image (linked at address 0) |

The configuration files and the build variables (`-DEXTRA_CONF_FILE`,
`-DZOM_OTA`, `-DZBOOT_IMAGE_VERSION`, `-DZBOOT_HDA_ARGS`) are described in
[Configuration](configuration.md#configuration-files).

The application also builds for two test targets, where the terminal runs
on your own terminal:

```shell
west build -b native_sim app/zephyr-mac -d build/native
west build -b qemu_m68k/qemu_virt_m68k_m68000 app/zephyr-mac -d build/m68k
```

### Builds from a git worktree

!!! warning "A plain `west build` in a worktree builds the wrong tree"

    A git worktree of this repository lies outside the west workspace, and
    the manifest of the workspace still points at the main checkout. A
    plain `west build` in the worktree therefore builds the module of the
    main checkout.

[`tests/e2e/worktree_modules.sh`](https://github.com/benjaminSchilling33/zephyntosh/blob/main/tests/e2e/worktree_modules.sh)
solves this. Sourced after `tools/env.sh`, it sets the bash array
`zom_cmake_modules` to `-DZEPHYR_MODULES=<this tree>;<workspace modules>`;
in the main checkout the array is empty. All scripts `tests/e2e/snow_*.sh`
use it.

```shell
cd <worktree>
export ZEPHYR_BASE=<workspace>/zephyr
. tools/env.sh
. tests/e2e/worktree_modules.sh
west build -p -b mac_se app/zephyr-mac -d build/se -- -DEXTRA_CONF_FILE=emu.conf "${zom_cmake_modules[@]}"
west twister -T tests/games -p native_sim -x="${zom_cmake_modules[0]#-D}"
```

`<worktree>` is the directory of the git worktree, `<workspace>` the west
workspace.

## Snow emulator

[Snow](glossary.md#snow) emulates a Macintosh SE FDHD with 4 MB and a
DaynaPORT on SCSI ID 4 behind a NAT. Build the runner once, then boot an
image:

```shell
emu/setup-snow.sh
HD_ID=1 HD_COPY=1 emu/run-snow.sh build/se/zephyr/zephyr-mac.hda
```

Setup, the ROM, all options, the control commands and the networking are
described in [Emulator](emulator.md).

`tools/snow_irqprof.py` builds a CPU profile from the instruction trace of
a running `snow-headless`:

```shell
tools/snow_irqprof.py --elf build/se/zephyr/zephyr.elf --port 5890
```

`snow-headless` must have been started with `--control 5890`. The tool
prints the share of interrupt, busy-thread and idle time, the cycles per
call and the calls per second of the VIA, timer and ADB handlers, and the
functions that use most time in interrupt context. Snow executes `STOP` as
a no-op, so the idle loop spins; the tool counts that as idle.

## Samples

The following table lists the samples in
[`samples/`](https://github.com/benjaminSchilling33/zephyntosh/tree/main/samples).
All three build for `mac_classic` and `mac_se`.

| Sample | Shows | Used by |
|---|---|---|
| `samples/hello` | the text console, the boot-info block, the system timer; with `fault.conf` a fatal error, with `reboot.conf` a reboot | the boot test ([Boot and ZBoot](boot.md#tests)) |
| `samples/adb_echo` | the ADB keyboard and mouse: echoes keys and mouse reports | `samples/adb_echo/snow_echo.sh` ([ADB](adb.md#tests)) |
| `samples/net_dayna` | SCSI, the DaynaPORT driver and DHCPv4 with a shell on the serial port, without the rest of the application | a build check ([SCSI and DaynaPORT](scsi-net.md#network-stack)) |

To build a sample:

```shell
west build -p -b mac_se samples/hello -d build/hello_se
```

You should see `build/hello_se/zephyr/zephyr-mac.hda`, which boots like the
application image. Zephyr's own samples `hello_world` and `philosophers`
also run on the two boards.

## Adding a full-screen program

`opencode`, `zweb`, the games and `zdemo` follow one pattern. Use
`subsys/games/pong` as the template.

1. Split logic and screen. Put the logic into a `*_core.c` without calls to
   the operating system (`CONFIG_MAC_<NAME>_CORE`), so that ztest can run
   it on native_sim and QEMU. Put the drawing into `*_draw.c` and the shell
   command into `*_shell.c` (`CONFIG_MAC_<NAME>`, with
   `depends on SHELL_BACKEND_MAC`).
2. Register a shell command with `SHELL_CMD_ARG_REGISTER()`. Refuse to run
   on other shells: `if (sh != shell_backend_mac_get_ptr())`.
3. Take the screen and the keyboard, and give them back:

    ```c
    shell_mac_suspend(true);      /* shell output dropped, keys not delivered */
    mt_console_attach(false);     /* printk goes to the serial port only */
    run();                        /* your loop */
    shell_mac_suspend(false);     /* clean screen, printk back on the screen */
    ```

4. Read keys. For held keys (games), use `INPUT_CALLBACK_DEFINE()` and the
   press and release events, and ignore events while your program is not
   active. For typed text with auto-repeat and modifiers, call
   `maccon_kbd_redirect(sink)`, and `maccon_kbd_redirect(NULL)` at the end,
   as `zweb` does. The sink must not block.
5. Draw. Text goes through `<mac/mactext.h>` (`mt_put_str()`,
   `mt_put_run()`, `mt_clear_rows()`, `mt_set_attr()`, `mt_flush()`; 85 ×
   34 cells). Graphics go straight into the frame buffer of 512 × 342
   pixels at `0x3FA700` (64 bytes per row, 1 = black). Draw only what
   changed, keep writes aligned to bytes, and build the drawing file with
   `-O2` (see `subsys/games/pong/CMakeLists.txt`).
6. Keep time. The system tick is 120 Hz: use a periodic `k_timer` with a
   divisor of 120 (30 or 40 frames per second), and catch up late frames
   with additional logic steps.
7. Wire it up. Add the Kconfig file with `rsource` to
   `modules/mac-classic/Kconfig` and the directory with
   `add_subdirectory()` to `modules/mac-classic/CMakeLists.txt`. Enable the
   option in both `app/zephyr-mac/boards/mac_*.conf`. Add
   `tests/<area>/<name>`, a `tests/e2e/snow_<name>.sh` and a
   `docs/<name>.md`, and list the command in
   [Shell commands](shell-commands.md).

## Documentation

The documentation is this site: Markdown in `docs/`, built with
[Zensical](https://zensical.org) from `zensical.toml` in the repository
root. GitHub Actions publishes it to
<https://benjaminschilling33.github.io/zephyntosh/> on every push to `main`
(`.github/workflows/docs.yml`).

### Preview and build

Zensical is not part of the firmware build. Give it a venv of its own:

```shell
python3 -m venv ~/.venvs/zensical
~/.venvs/zensical/bin/pip install -r docs/requirements.txt
```

Then, in the repository root:

```shell
~/.venvs/zensical/bin/zensical serve
~/.venvs/zensical/bin/zensical build --clean
python3 -I tools/check_docs.py
python3 -I tools/check_docs.py --orphans
```

`zensical serve` gives a live preview at
`http://localhost:8000/zephyntosh/`. `zensical build --clean` writes the
static site to `site/`. `tools/check_docs.py`
checks links, images and anchors in all Markdown files, including the
`README.md` files outside `docs/`; with `--orphans` it also lists
screenshots that no page mentions. It does not need Zensical.

`zensical.toml` sets `strict = true`: a link to a page or an anchor that
does not exist stops the build.

### Publishing

Every push to `main` builds and deploys the site. The workflow can also be
started by hand (Actions, Documentation, "Run workflow").

Set the source of GitHub Pages to "GitHub Actions" (Settings, Pages, "Build
and deployment"). With the other source, "Deploy from a branch", GitHub
renders the `README.md` with Jekyll on every push and deploys that as well:
a page without search and navigation. The workflow waits for such a branch
build before it deploys, so the Zensical site stays online with either
setting; with "GitHub Actions" the wait and the second build go away.

### Writing pages

The style rules (page structure, code blocks, keys, tables, terms) are in
the section "Documentation style" of
[CONTRIBUTING.md](https://github.com/benjaminSchilling33/zephyntosh/blob/main/CONTRIBUTING.md).
In short:

* A new page goes into `docs/` and into the `nav` list in `zensical.toml`.
* A feature page has the sections Use, Keys, Configuration, How it works,
  Tests and Limits, in this order.
* Each fact has one place. The arguments of a shell command are in
  [Shell commands](shell-commands.md), the options of a feature on its own
  page, the build steps on this page.
* Screenshots go to `docs/screenshots/` (512 × 342, 1-bit PNG), with a
  descriptive alternative text and a caption.
* The site is public: no ROMs, disk images, credentials or local paths.
