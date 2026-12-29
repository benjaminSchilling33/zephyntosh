#!/usr/bin/env bash
# Run the emulated Mac (SE FDHD by default, 4 MB RAM) headless with snow-headless.
#
#   ./run-snow.sh [DISK.hda] [extra snow-headless options...]
#
# Defaults (override with env vars):
#   ROM=$ZOM_ROM_DIR/rom-mac_se_fdhd.bin (falls back to rom-mac_se.bin, then rom-mac_plus_v3.bin;
#                                        ZOM_ROM_DIR defaults to emu/roms)
#   SNOW_HEADLESS=emu/bin/snow-headless (built by setup-snow.sh)
#   RAM_MB=4  HD_ID=0  DAYNA_ID=4 (empty = no DaynaPORT)  NET=nat
#   CONTROL=5555 (TCP control port, empty = none)  SPEED=video (real time) | fast
#   HD_COPY=1  -> boot from a throw-away copy of the disk image (keeps the image pristine)
#   SERIAL_LOG=logs/serial.log  (captured SCC A/B output)
# Everything after the disk image is passed to snow-headless (see README.md), e.g.
#   ./run-snow.sh disks/nugget-v0.6/nugget-68k-hd.hda --script tests/boot-nugget.snow --exit-after-script
set -euo pipefail
EMU="$(cd "$(dirname "$0")" && pwd)"
BIN="${SNOW_HEADLESS:-$EMU/bin/snow-headless}"
ROMS="${ZOM_ROM_DIR:-$EMU/roms}"

if [[ -z "${ROM:-}" ]]; then
  for r in rom-mac_se_fdhd.bin rom-mac_se.bin rom-mac_plus_v3.bin; do
    if [[ -f "$ROMS/$r" ]]; then ROM="$ROMS/$r"; break; fi
  done
fi
[[ -n "${ROM:-}" && -f "$ROM" ]] || { echo "No ROM found in $ROMS (see README.md)" >&2; exit 2; }

args=(--rom "$ROM" --ram-mb "${RAM_MB:-4}" --speed "${SPEED:-video}")
if [[ $# -gt 0 && "$1" != -* ]]; then
  args+=(--hd "${HD_ID:-0}=$1"); shift
fi
[[ "${HD_COPY:-0}" == 1 ]] && args+=(--hd-copy)
DAYNA_ID="${DAYNA_ID-4}"
[[ -n "$DAYNA_ID" ]] && args+=(--daynaport "$DAYNA_ID" --net "${NET:-nat}")
CONTROL="${CONTROL-5555}"
[[ -n "$CONTROL" ]] && args+=(--control "$CONTROL")
LOGDIR="${ZOM_LOGS:-$EMU/logs}"
# emu/tests/*.snow write their pictures to screenshots/ (run them from emu/)
mkdir -p "$LOGDIR" "$EMU/screenshots"
args+=(--serial-log "${SERIAL_LOG:-$LOGDIR/serial.log}")

exec "$BIN" "${args[@]}" "$@"
