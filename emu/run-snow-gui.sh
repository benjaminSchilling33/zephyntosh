#!/usr/bin/env bash
# Start the official Snow GUI (prebuilt release binary) under WSLg / X11 / Wayland.
#   ./run-snow-gui.sh [ROM-or-workspace.snoww]
# Disks, DaynaPORT etc. are configured in the GUI (Machine/Drives menus) and can be saved as a
# workspace (.snoww). Default ROM: roms/rom-mac_se_fdhd.bin.
set -euo pipefail
EMU="$(cd "$(dirname "$0")" && pwd)"
# WSLg: Snow's Wayland backend dies with "Broken pipe"; use X11 (DISPLAY=:0). The X11 keyboard
# libs Snow needs (libxkbcommon-x11, libxcb-xkb) were extracted to opt/gui-libs (no sudo).
export WAYLAND_DISPLAY=
export LD_LIBRARY_PATH="$EMU/opt/gui-libs/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$EMU/opt/snow-1.6.0/snowemu" "${1:-$EMU/roms/rom-mac_se_fdhd.bin}" "${@:2}"
