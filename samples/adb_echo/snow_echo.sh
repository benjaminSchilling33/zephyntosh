#!/usr/bin/env bash
# Build samples/adb_echo for mac_se and run it in Snow: types keys through
# Snow's ADB keyboard and checks the echo on SCC A, saves a screenshot. Then
# snow_echo.py boots it again and checks Snow's ADB mouse: moves, click,
# button held and released, drags (see there).
#   samples/adb_echo/snow_echo.sh [--no-build]
# Logs: $ZOM_LOGS/adb-snow-*.log, screenshot: $OUT (default ${TMPDIR:-/tmp}/adb-snow)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
# shellcheck disable=SC1091
. "$ROOT/tools/env.sh" >/dev/null
OUT="${OUT:-${TMPDIR:-/tmp}/adb-snow}"
BUILD="$ROOT/build/adb-echo-mac_se"
LOGS="$ZOM_LOGS"
mkdir -p "$OUT" "$LOGS"
if [[ "${1:-}" != --no-build ]]; then
  # in a git worktree: build this tree's module, not the one of the main checkout
  # shellcheck source=../../tests/e2e/worktree_modules.sh
  . "$ROOT/tests/e2e/worktree_modules.sh"
  west build -p always -b mac_se -d "$BUILD" "$HERE" -- "${zom_cmake_modules[@]}" \
    > "$LOGS/adb-snow-build.log" 2>&1 || { tail -30 "$LOGS/adb-snow-build.log"; exit 1; }
fi
sed "s|@OUT@|$OUT|" "$HERE/snow_echo.snow" > "$OUT/echo.snow"
rm -f "$OUT/serial.log" "$OUT/adb-echo.png"
cd "$ROOT/emu"
rc=0
HD_COPY=1 HD_ID=1 DAYNA_ID= CONTROL= SPEED=fast SERIAL_LOG="$OUT/serial.log" \
  timeout 300 ./run-snow.sh "$BUILD/zephyr/zephyr-mac.hda" \
  --script "$OUT/echo.snow" --exit-after-script > "$LOGS/adb-snow-run.log" 2>&1 || rc=$?
cp "$OUT/serial.log" "$LOGS/adb-snow-serial.log"
grep -q "caps:ABCxyz" "$OUT/serial.log" && grep -q "Hello ADB!" "$OUT/serial.log" || rc=1
python3 "$HERE/snow_echo.py" --elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" \
  --out "$OUT" --logs "$LOGS" || rc=1
echo "snow_echo: rc=$rc (serial: $LOGS/adb-snow-serial.log, screenshot: $OUT/adb-echo.png)"
exit $rc
