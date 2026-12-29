#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# M1 boot test: build the images, boot them in snow-headless (emulated Mac SE
# FDHD, 4 MB, reverse-engineered SE FDHD ROM) from a ZBoot SCSI disk, and
# check the on-screen text (mactext shadow buffer + frame buffer pixels) and
# the SCC A capture.
#
#   tests/boot/test_boot.sh [--no-build] [SCENARIO...]
#
# Scenarios (default: all):
#   hello_id1     hello sample on SCSI ID 1, no other disk (+ ZBoot prompt shot)
#   hello_id0     hello sample on SCSI ID 0
#   with_nugget   nugget-linux disk on ID 0 + Zephyr on ID 1 -> Zephyr boots
#   key_macos     same, key pressed at the ZBoot prompt -> nugget boots instead
#   hello_world   $ZEPHYR_BASE/samples/hello_world
#   philosophers  $ZEPHYR_BASE/samples/philosophers (threads, mutexes, timer)
#   fault         address error -> fatal error dump on screen
#   reboot        sys_reboot() -> ROM restart -> ZBoot -> Zephyr again
#
# Screenshots go to docs/screenshots/m1-*.png, logs to $ZOM_LOGS/m1-*.log.
# Environment: tools/env.sh (ZEPHYR_SDK_INSTALL_DIR etc.); the nugget-linux
# disk for with_nugget/key_macos comes from $ZOM_NUGGET_HDA (default
# emu/disks/nugget-v0.6/nugget-68k-hd.hda; see docs/emulator.md).
set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/tools/env.sh" >/dev/null
cd "$ROOT"

BUILD=1
if [[ "${1:-}" == "--no-build" ]]; then BUILD=0; shift; fi
SCENARIOS=("$@")
[[ ${#SCENARIOS[@]} -eq 0 ]] && SCENARIOS=(hello_id1 hello_id0 with_nugget key_macos hello_world philosophers fault reboot)

SHOTS="$ROOT/docs/screenshots"
LOGS="$ZOM_LOGS"
NUGGET="${ZOM_NUGGET_HDA:-$ROOT/emu/disks/nugget-v0.6/nugget-68k-hd.hda}"
BOARD="${BOARD:-mac_se}"
mkdir -p "$SHOTS" "$LOGS"
# shellcheck disable=SC1091
source "$ROOT/tests/e2e/worktree_modules.sh"

build() { # dir app [extra west args...]
  local dir=$1 app=$2; shift 2
  [[ $BUILD == 1 ]] || return 0
  if [[ ${#zom_cmake_modules[@]} -gt 0 ]]; then
    if [[ " $* " == *" -- "* ]]; then set -- "$@" "${zom_cmake_modules[@]}"
    else set -- "$@" -- "${zom_cmake_modules[@]}"; fi
  fi
  echo "== build $app -> $dir"
  if ! west build -p auto -b "$BOARD" "$app" -d "$dir" "$@" > "$LOGS/m1-build-$(basename "$dir").log" 2>&1; then
    echo "BUILD FAILED: see $LOGS/m1-build-$(basename "$dir").log"; return 1
  fi
}

check() { # name elf args...
  local name=$1 elf=$2; shift 2
  echo "== scenario $name"
  if python3 -I "$HERE/check_boot.py" --elf "$elf" --log "$LOGS/m1-snow-$name.log" "$@" \
       > "$LOGS/m1-test-$name.log" 2>&1; then
    echo "   PASS"; PASSED+=("$name")
  else
    echo "   FAIL (see $LOGS/m1-test-$name.log)"; tail -5 "$LOGS/m1-test-$name.log" | sed 's/^/   | /'
    FAILED+=("$name")
  fi
}

PASSED=(); FAILED=()
B=build/m1
HELLO=$B/hello/zephyr
want() { local s; for s in "${SCENARIOS[@]}"; do [[ $s == "$1" ]] && return 0; done; return 1; }

if want hello_id1 || want hello_id0 || want with_nugget || want key_macos; then
  build $B/hello samples/hello || exit 1
fi

want hello_id1 && check hello_id1 $HELLO/zephyr.elf --hd 1=$HELLO/zephyr-mac.hda --wait 25 \
  --expect "*** Booting Zephyr OS" --expect "Boot: ZBoot v2 from SCSI ID 1" --expect MAC-HELLO-OK \
  --serial-expect MAC-HELLO-OK \
  --break-shot 3f1000 "$SHOTS/m1-zboot-loader.png" --screenshot "$SHOTS/m1-hello-id1.png"

want hello_id0 && check hello_id0 $HELLO/zephyr.elf --hd 0=$HELLO/zephyr-mac.hda --wait 25 \
  --expect "Boot: ZBoot v2 from SCSI ID 0" --expect MAC-HELLO-OK --screenshot "$SHOTS/m1-hello-id0.png"

if [[ -f "$NUGGET" ]]; then
  want with_nugget && check with_nugget $HELLO/zephyr.elf --hd 0="$NUGGET" --hd 1=$HELLO/zephyr-mac.hda \
    --wait 25 --expect "Boot: ZBoot v2 from SCSI ID 1" --expect MAC-HELLO-OK \
    --screenshot "$SHOTS/m1-hello-with-nugget.png"
  want key_macos && check key_macos $HELLO/zephyr.elf --hd 0="$NUGGET" --hd 1=$HELLO/zephyr-mac.hda \
    --wait 45 --key space --expect-not MAC-HELLO-OK --serial-expect "Linux version" \
    --screenshot "$SHOTS/m1-key-skips-zephyr.png"
else
  echo "== nugget disk not found ($NUGGET): skipping with_nugget, key_macos"
fi

if want hello_world; then
  build $B/hello_world "$ZEPHYR_BASE"/samples/hello_world && \
  check hello_world $B/hello_world/zephyr/zephyr.elf --hd 1=$B/hello_world/zephyr/zephyr-mac.hda \
    --wait 15 --expect "Hello World! $BOARD" --screenshot "$SHOTS/m1-hello_world.png"
fi

if want philosophers; then
  build $B/philosophers "$ZEPHYR_BASE"/samples/philosophers && \
  check philosophers $B/philosophers/zephyr/zephyr.elf --hd 1=$B/philosophers/zephyr/zephyr-mac.hda \
    --wait 40 --expect "Philosopher 0" --expect "Philosopher 5" --expect "EATING" \
    --screenshot "$SHOTS/m1-philosophers.png"
fi

if want fault; then
  build $B/fault samples/hello -- -DEXTRA_CONF_FILE=fault.conf && \
  check fault $B/fault/zephyr/zephyr.elf --hd 1=$B/fault/zephyr/zephyr-mac.hda \
    --wait 20 --expect "Fault demo" --expect "ZEPHYR FATAL ERROR" --screenshot "$SHOTS/m1-fatal-error.png"
fi

if want reboot; then
  build $B/reboot samples/hello -- -DEXTRA_CONF_FILE=reboot.conf && \
  check reboot $B/reboot/zephyr/zephyr.elf --hd 1=$B/reboot/zephyr/zephyr-mac.hda \
    --wait 30 --no-pixel-check --serial-count "Booting Zephyr" 2 --serial-expect "Reboot demo"
fi

echo
echo "passed: ${PASSED[*]:-none}"
echo "failed: ${FAILED[*]:-none}"
[[ ${#FAILED[@]} -eq 0 ]]
