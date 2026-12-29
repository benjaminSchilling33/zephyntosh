#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Build app/zephyr-mac and run snow_floppy.py: boot from SCSI, insert generated
# floppy images (800K/400K GCR, 800K HFS, DiskCopy 4.2, 1440K FAT and MFM)
# into the SuperDrive and check `floppy status|read|sum|fill|mount|ls|cat|
# eject` against the images (see snow_floppy.py).
#
#   . tools/env.sh
#   tests/e2e/snow_floppy.sh [snow_floppy.py options, e.g. --quick --only p800,fat1440]
#
# FLOPPY_BOARD=mac_se (default) builds the emulator flavour (emu.conf);
# FLOPPY_BOARD=mac_classic builds the real-machine image exactly as for the
# hardware (`west build -b mac_classic app/zephyr-mac`) and runs that in Snow.
# FLOPPY_MACHINES (default "fdhd classic se") are the snow machines to run
# the image on: SE FDHD with SuperDrives, Classic (no drive 1), SE with 800K
# drives and a plain IWM (see snow_floppy.py).
# FAT needs the fatfs west module (west.yml); in a git worktree it is taken
# from $ZOM_FATFS_MODULE or the workspace's modules/fs/fatfs.
set -euo pipefail

: "${ZEPHYR_ON_MAC:?source tools/env.sh first}"
cd "$ZEPHYR_ON_MAC"
LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$LOGS"
BOARD="${FLOPPY_BOARD:-mac_se}"
BUILD="${FLOPPY_BUILD:-build/floppy_$BOARD}"

# In a git worktree: this tree's mac-classic module with the workspace's
# other modules (zom_cmake_modules).
# shellcheck source=worktree_modules.sh
. tests/e2e/worktree_modules.sh
extra=("${zom_cmake_modules[@]}")
if [ "$BOARD" = mac_se ]; then
	extra+=("-DEXTRA_CONF_FILE=emu.conf")
fi

if [ -z "${FLOPPY_NO_BUILD:-}" ]; then
	west build -p -b "$BOARD" app/zephyr-mac -d "$BUILD" -- "${extra[@]}" \
		> "$LOGS/floppy-build-$BOARD.log" 2>&1 ||
		{ tail -30 "$LOGS/floppy-build-$BOARD.log"; exit 1; }
fi

rc=0
for machine in ${FLOPPY_MACHINES:-fdhd classic se}; do
	echo "== $BOARD image on snow machine $machine"
	python3 tests/e2e/snow_floppy.py \
		--elf "$BUILD/zephyr/zephyr.elf" --hda "$BUILD/zephyr/zephyr-mac.hda" --logs "$LOGS" \
		--machine "$machine" --tag "$BOARD-$machine" "$@" || rc=1
done
exit $rc
