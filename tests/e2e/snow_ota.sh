#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build two emulator flavours of app/zephyr-mac for the Mac SE (A = 1.0.0,
# B = 2.0.0, told apart by the boot banner "build ota-A/B") and run
# snow_ota.py: MCUmgr OTA with smpmgr over UDP through smp_udp_relay.py
# (upload, test boot, revert, confirm, corrupt and interrupted uploads,
# power cycle).
#
#   . tools/env.sh
#   tests/e2e/snow_ota.sh [snow_ota.py options, e.g. --control 5820 --shots DIR]
#
# Needs: the m68k toolchain and west (tools/env.sh), snow-headless
# ($SNOW_HEADLESS), the Mac SE FDHD ROM ($ZOM_ROM_DIR/rom-mac_se_fdhd.bin),
# smpmgr in $ZOM_VENV (pip install smpmgr), host address 127.0.0.2 and UDP
# ports 1337 (on 127.0.0.2) and 5821 free.
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
. tests/e2e/worktree_modules.sh

for v in A:1.0.0 B:2.0.0; do
	n=${v%%:*}
	west build -p -b mac_se app/zephyr-mac -d "build/ota_mac_se_$n" -- -DEXTRA_CONF_FILE=emu.conf \
		"${zom_cmake_modules[@]}" -DZBOOT_IMAGE_VERSION="${v#*:}" -DBUILD_VERSION="ota-$n" \
		> "$LOGS/ota-build-$n.log" 2>&1 || { tail -30 "$LOGS/ota-build-$n.log"; exit 1; }
done

python3 tests/e2e/snow_ota.py \
	--hda-a build/ota_mac_se_A/zephyr/zephyr-mac.hda --elf-a build/ota_mac_se_A/zephyr/zephyr.elf \
	--ota-a build/ota_mac_se_A/zephyr/zephyr-ota.bin --ota-b build/ota_mac_se_B/zephyr/zephyr-ota.bin \
	--logs "$LOGS" "$@"
