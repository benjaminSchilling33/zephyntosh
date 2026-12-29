---
title: "Repository layout"
description: "Where things are in the Zephyntosh repository and where new code goes: application, drivers, subsystems, libraries, samples and tests."
---

# Repository layout

This page shows where things are in the repository and where new code
goes. The repository root is the west manifest and one Zephyr module
(`zephyr/module.yml` points at `modules/mac-classic`). The directories of
the module and its APIs are in [Module and drivers](module.md).

```text
west.yml                   west manifest
zephyr/                    module.yml, patches.yml and the m68k arch patches
app/zephyr-mac/            the firmware image (zephyr-mac.hda): configuration only
├── prj.conf               base system and features common to all boards
├── boards/<board>.conf    base system and the "features" section per board
├── emu.conf               network settings for Snow
├── release.conf           the image for the SD card: DaynaPORT CRC check
├── ota.conf               MCUmgr OTA, added for mac_classic and mac_se
└── src/main.c             starts the opencode terminal where no shell does
modules/mac-classic/
├── boards/ soc/ dts/      boards mac_classic and mac_se, SoC, devicetree and bindings
├── drivers/               hardware: VIA, SCC, text console, ADB, NCR 5380 SCSI,
│                          DaynaPORT, boot disk as flash, floppy, entropy
├── subsys/                features that can be switched off, one Kconfig option each
├── lib/                   libraries without a feature of their own (floppy formats, HFS)
├── include/               public headers (<mac/...>, <maccon/...>)
├── loader/                ZBoot and the disk image builder (mkdisk.py)
└── emul/ scripts/         test helpers, font and logo generators
samples/                   small applications (hello, adb_echo, net_dayna)
tests/                     unit and driver tests (twister), boot and end-to-end tests in Snow
host/macterm/              macterm, the bridge to opencode for the PC
tools/                     env.sh, zwebproxy, ota_upload.py, check_docs.py and others
emu/                       the Snow runner and its scripts
docs/                      the sources of this site, and the screenshots
```

## Where new code goes

* **`app/`** holds images, and an image is configuration: Kconfig
  fragments and a trivial `main()`. It has no feature code. A second image,
  for example a kiosk without the terminal, is another directory with
  other `.conf` files.
* **`drivers/`** talk to hardware and implement Zephyr driver APIs.
* **`subsys/`** are features that a user sees: a shell command or a
  service. Each has a Kconfig option and builds nothing when it is off.
  The application switches them on in the "features" section of the board
  files.
* **`lib/`** is portable code that other parts use and that is unit-tested
  on native_sim. It has no option that a user would switch.
* **`samples/`** show one part of the module without the application
  ([Samples](development.md#samples)).
* **`tests/`** hold one suite per driver or feature
  ([Testing](testing.md)).

The option of each feature, the configuration files and how to switch a
feature off are in [Configuration](configuration.md).

## Paths before the restructure

In an earlier layout the application was `app/maccon`, and the terminal was
in `modules/mac-classic/lib/maccon`. For a branch that started before the
change: merge, then run `tools/restructure_paths.sh`, and move files that
the branch added under the old directories with `git mv`. The script
rewrites the old paths in all tracked text files and can be run more than
once; with `--check` it only lists the files.
