#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build the emulator flavour of app/zephyr-mac for the Mac SE with the zweb
# proxy port set to a free port, start tools/webproxy/zwebproxy.py there and
# run snow_web.py (zweb: start page, test page, paging, link, back, find,
# form field, search + a real https page, quit with Q/Esc/Cmd-Q).
# WEB_HW=1 additionally builds the mac_classic hardware image and boots it
# (--boot-only: zweb starts and quits; it points at 10.0.0.3).
#
#   . tools/env.sh
#   tests/e2e/snow_web.sh [snow_web.py options, e.g. --no-external --wikipedia]
#
# Screenshots go to docs/screenshots/web-*.png unless --shots is given.
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
PORT="${WEB_PORT:-$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')}"
BUILD="build/web_mac_se_$PORT"
. tests/e2e/worktree_modules.sh

west build -p -b mac_se app/zephyr-mac -d "$BUILD" -- \
	-DEXTRA_CONF_FILE=emu.conf -DCONFIG_MAC_WEB_PROXY_PORT="$PORT" "${zom_cmake_modules[@]}" \
	> "$LOGS/web-build.log" 2>&1 || { tail -30 "$LOGS/web-build.log"; exit 1; }

rc=0
python3 tests/e2e/snow_web.py \
	--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --port "$PORT" \
	--logs "$LOGS" \
	--proxy "python3 tools/webproxy/zwebproxy.py --host 127.0.0.1 --port $PORT --log $LOGS/web-requests.log" \
	"$@" || rc=$?

if [ "${WEB_HW:-0}" = 1 ]; then
	west build -p -b mac_classic app/zephyr-mac -d build/web_mac_classic -- "${zom_cmake_modules[@]}" \
		> "$LOGS/web-build-classic.log" 2>&1 || { tail -30 "$LOGS/web-build-classic.log"; exit 1; }
	python3 tests/e2e/snow_web.py --boot-only --shot-prefix web-hw --shots "$LOGS" \
		--elf build/web_mac_classic/zephyr/zephyr.elf \
		--hda build/web_mac_classic/zephyr/zephyr-mac.hda --logs "$LOGS" || rc=$?
fi
exit $rc
