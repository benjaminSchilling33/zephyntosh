#!/usr/bin/env bash
# Run MAME 0.276 (Debian package extracted to opt/mame-0.276) - secondary emulator, NO ethernet.
#
#   ./run-mame.sh [DISK.hda] [extra MAME options...]
#
# Env: MACHINE=macplus (default; macse/macsefd need the missing ADB MCU ROM 342s0440-b.bin)
#      HEADLESS=1   -> -video none -sound none -nothrottle (combine with -seconds_to_run N,
#                      -autoboot_script x.lua for screenshots: manager.machine.video:snapshot())
#      GDB=23946    -> start halted with the gdbstub on that port (target remote :23946)
# The disk image is used through a throw-away copy in $TMPDIR named *.hd (MAME rejects .hda);
# it is attached as SCSI ID 6 (MAME's default harddisk slot). Snapshots go to emu/screenshots/mame/.
set -euo pipefail
EMU="$(cd "$(dirname "$0")" && pwd)"
MAMEROOT="$EMU/opt/mame-0.276"
export LD_LIBRARY_PATH="$MAMEROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
MACHINE="${MACHINE:-macplus}"
[[ -d "$EMU/mame/roms/macplus" ]] || python3 -I "$EMU/scripts/prepare-mame-roms.py" >/dev/null
mkdir -p "$EMU/mame/cfg" "$EMU/mame/nvram" "$EMU/mame/diff" "$EMU/screenshots/mame"

args=("$MACHINE" -rompath "$EMU/mame/roms" -cfg_directory "$EMU/mame/cfg" -nvram_directory "$EMU/mame/nvram"
      -diff_directory "$EMU/mame/diff" -snapshot_directory "$EMU/screenshots/mame" -skip_gameinfo -nomouse)
[[ "$MACHINE" == macplus ]] && args+=(-ramsize 4M -kbd "")
if [[ $# -gt 0 && "$1" != -* ]]; then
  copy="${TMPDIR:-/tmp}/mame-$$-$(basename "${1%.*}").hd"
  cp "$1" "$copy"; args+=(-hard "$copy"); shift
fi
[[ "${HEADLESS:-0}" == 1 ]] && args+=(-video none -sound none -nothrottle)
[[ -n "${GDB:-}" ]] && args+=(-debug -debugger gdbstub -debugger_port "$GDB")
exec "$MAMEROOT/usr/games/mame" "${args[@]}" "$@"
