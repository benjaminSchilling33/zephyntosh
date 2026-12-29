#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build the emulator flavour of app/zephyr-mac for the Mac SE, start a local
# macterm on a free port and run snow_maccon_e2e.py (boot -> shell ->
# `opencode` -> macterm -> back to the shell -> `macos`).
#
#   . tools/env.sh
#   tests/e2e/snow_maccon_e2e.sh [--prompts 0|1|2] [other snow_maccon_e2e.py options]
#
# Needs: the m68k toolchain and west (tools/env.sh), snow-headless
# ($SNOW_HEADLESS), the Mac SE FDHD ROM ($ZOM_ROM_DIR/rom-mac_se_fdhd.bin),
# and `opencode` on PATH for macterm. --prompts 1/2 send real model prompts.
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
PORT="${E2E_PORT:-$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')}"
BUILD="build/e2e_mac_se_$PORT"
WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT
. tests/e2e/worktree_modules.sh

west build -p -b mac_se app/zephyr-mac -d "$BUILD" -- \
	-DEXTRA_CONF_FILE=emu.conf -DCONFIG_MACCON_PORT="$PORT" "${zom_cmake_modules[@]}" \
	> "$LOGS/e2e-build.log" 2>&1 ||
	{ tail -30 "$LOGS/e2e-build.log"; exit 1; }

python3 tests/e2e/snow_maccon_e2e.py \
	--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --port "$PORT" \
	--logs "$LOGS" --macos \
	--macterm "python3 host/macterm/macterm.py --host 127.0.0.1 --port $PORT --dir $WORKDIR --width 84 --rows 30" \
	"$@"
