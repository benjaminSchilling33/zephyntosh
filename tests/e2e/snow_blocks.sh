#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build app/zephyr-mac and run snow_blocks.py: boot -> shell -> `zblocks`
# (moves, key repeat, rotation, soft/hard drop, a 2-row clear, hold, pause,
# game over, Space restarts, Q back to the shell, frame buffer vs game
# state, frame rate); `zblocks demo` (lines cleared by the autopilot, Esc);
# Cmd-Q.
#
#   . tools/env.sh
#   tests/e2e/snow_blocks.sh [snow_blocks.py options, e.g. --control 5830 --shots DIR]
#
# BLOCKS_BOARD=mac_se (default) builds the emulator flavour (emu.conf);
# BLOCKS_BOARD=mac_classic builds the real-machine image exactly as for the
# hardware (`west build -b mac_classic app/zephyr-mac`) and runs that in Snow.
# Screenshots go to docs/screenshots/blocks-*.png unless --shots is given.
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
BOARD="${BLOCKS_BOARD:-mac_se}"
BUILD="${BLOCKS_BUILD:-build/blocks_$BOARD}"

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
if [ "$BOARD" = mac_se ]; then
	extra+=("-DEXTRA_CONF_FILE=emu.conf")
fi

if [ -z "${BLOCKS_NO_BUILD:-}" ]; then
	west build -p -b "$BOARD" app/zephyr-mac -d "$BUILD" -- "${extra[@]}" \
		> "$LOGS/blocks-build-$BOARD.log" 2>&1 ||
		{ tail -30 "$LOGS/blocks-build-$BOARD.log"; exit 1; }
fi

python3 tests/e2e/snow_blocks.py \
	--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --logs "$LOGS" \
	--tag "$BOARD" "$@"
