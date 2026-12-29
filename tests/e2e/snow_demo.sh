#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build app/zephyr-mac and run snow_demo.py: boot -> shell -> `zdemo` (every
# part appears in order and animates, demo clock, back to the shell after
# the credits, frame rate per part from the serial stats); `zdemo loop 6`
# (Space skips, loop wraps, Q quits); `zdemo 3` + Esc; `zdemo 5` + Cmd-Q.
#
#   . tools/env.sh
#   tests/e2e/snow_demo.sh [snow_demo.py options, e.g. --control 5830 --min-fps 4]
#
# DEMO_BOARD=mac_se (default) builds the emulator flavour (emu.conf);
# DEMO_BOARD=mac_classic builds the real-machine image exactly as for the
# hardware (`west build -b mac_classic app/zephyr-mac`) and runs that in Snow.
# DEMO_NO_BUILD=1 reuses the build in DEMO_BUILD (default build/demo_$BOARD).
# Screenshots of each part go to the log directory (demo-part-N-$BOARD.png).
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
BOARD="${DEMO_BOARD:-mac_se}"
BUILD="${DEMO_BUILD:-build/demo_$BOARD}"

. tests/e2e/worktree_modules.sh
extra=("${zom_cmake_modules[@]}")
if [ "$BOARD" = mac_se ]; then
	extra+=("-DEXTRA_CONF_FILE=emu.conf")
fi

if [ -z "${DEMO_NO_BUILD:-}" ]; then
	west build -p -b "$BOARD" app/zephyr-mac -d "$BUILD" -- "${extra[@]}" \
		> "$LOGS/demo-build-$BOARD.log" 2>&1 ||
		{ tail -30 "$LOGS/demo-build-$BOARD.log"; exit 1; }
fi

python3 tests/e2e/snow_demo.py \
	--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --logs "$LOGS" \
	--tag "$BOARD" "$@"
