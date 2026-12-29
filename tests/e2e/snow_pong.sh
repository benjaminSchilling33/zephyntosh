#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build the emulator flavour of app/zephyr-mac for the Mac SE and run
# snow_pong.py: boot -> shell -> `zpong` (two players on the emulated ADB
# keyboard, held keys) -> point -> pause -> Q back to the shell, frame
# rate from the serial console; `zpong demo` rally; Esc and Cmd-Q.
#
#   . tools/env.sh
#   tests/e2e/snow_pong.sh [snow_pong.py options, e.g. --control 5810 --shots DIR]
#
# Screenshots go to docs/screenshots/pong-*.png unless --shots is given.
# Needs: the m68k toolchain and west (tools/env.sh), snow-headless
# ($SNOW_HEADLESS) and the Mac SE FDHD ROM ($ZOM_ROM_DIR/rom-mac_se_fdhd.bin).
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
BUILD="${PONG_BUILD:-build/pong_mac_se}"

# In a git worktree of this repository the west manifest still points at the
# main checkout (and the worktree is outside the workspace): build this
# tree's mac-classic module with the workspace's other modules.
extra=()
wlist() { (cd "$ZEPHYR_BASE" && west list -f '{abspath}' "$@"); }
manifest="$(wlist manifest 2>/dev/null || true)"
if [ -n "$manifest" ] && [ "$(realpath "$manifest")" != "$(realpath "$ZEPHYR_ON_MAC")" ]; then
	mods="$ZEPHYR_ON_MAC"
	for p in $(wlist 2>/dev/null); do
		[ -f "$p/zephyr/module.yml" ] && [ "$(realpath "$p")" != "$(realpath "$manifest")" ] &&
			mods="$mods;$p"
	done
	extra+=("-DZEPHYR_MODULES=$mods")
fi

west build -p -b mac_se app/zephyr-mac -d "$BUILD" -- -DEXTRA_CONF_FILE=emu.conf "${extra[@]}" \
	> "$LOGS/pong-build.log" 2>&1 || { tail -30 "$LOGS/pong-build.log"; exit 1; }

python3 tests/e2e/snow_pong.py \
	--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --logs "$LOGS" "$@"
