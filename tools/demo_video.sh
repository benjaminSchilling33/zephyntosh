#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build the emulator image of app/zephyr-mac (mac_se + emu.conf) unless
# DEMO_NO_BUILD is set, and record `zdemo` with tools/demo_video.py:
# dist/zdemo-40c3.mp4 (2x, 1024x684), dist/zdemo-40c3.gif (preview) and the
# keyframes docs/screenshots/demo-*.png.
#
#   . tools/env.sh
#   tools/demo_video.sh [demo_video.py options, e.g. --scale 3 --out DIR]
#
# DEMO_BUILD (default build/demo_mac_se) is the build directory. The Python
# needs numpy, OpenCV and Pillow (the project venv, $ZOM_VENV).
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
BUILD="${DEMO_BUILD:-build/demo_mac_se}"
PY=python3
[ -n "${ZOM_VENV:-}" ] && [ -x "$ZOM_VENV/bin/python3" ] && PY="$ZOM_VENV/bin/python3"

. tests/e2e/worktree_modules.sh
if [ -z "${DEMO_NO_BUILD:-}" ]; then
	west build -p -b mac_se app/zephyr-mac -d "$BUILD" -- -DEXTRA_CONF_FILE=emu.conf \
		"${zom_cmake_modules[@]}" > "$LOGS/demo-video-build.log" 2>&1 ||
		{ tail -30 "$LOGS/demo-video-build.log"; exit 1; }
fi

"$PY" tools/demo_video.py --elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" "$@"
