# Source me from bash:  . tools/env.sh
#
# Sets up a shell for building and testing Zephyr on the Macintosh Classic.
# Every variable can be preset before sourcing; the defaults assume the west
# workspace layout from README.md:
#
#   <ws>/zephyr-on-mac   this repository (ZEPHYR_ON_MAC)
#   <ws>/zephyr          dmvo/zephyr m68k-rfc-tested-v5 + zephyr/patches.yml
#   <ws>/modules/lib/picolibc
#
# Variables:
#   ZEPHYR_ON_MAC          repository root (default: derived from this file)
#   ZEPHYR_BASE            Zephyr tree (default: $ZEPHYR_ON_MAC/../zephyr)
#   ZEPHYR_SDK_INSTALL_DIR Zephyr SDK with the m68k-zephyr-elf toolchain (required)
#   ZOM_VENV               Python venv with west + Zephyr requirements (optional)
#   SNOW_HEADLESS          snow-headless binary (default: emu/bin/snow-headless)
#   ZOM_ROM_DIR            directory with the Mac ROMs (default: emu/roms)
#   ZOM_LOGS               log directory for tests (default: $ZEPHYR_ON_MAC/build/logs)

_zom_here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export ZEPHYR_ON_MAC="${ZEPHYR_ON_MAC:-$_zom_here}"
unset _zom_here

if [ -n "${ZOM_VENV:-}" ] && [ -f "$ZOM_VENV/bin/activate" ]; then
	. "$ZOM_VENV/bin/activate"
fi

export ZEPHYR_BASE="${ZEPHYR_BASE:-$(cd "$ZEPHYR_ON_MAC/.." && pwd)/zephyr}"
export ZEPHYR_TOOLCHAIN_VARIANT="${ZEPHYR_TOOLCHAIN_VARIANT:-zephyr}"
if [ -z "${ZEPHYR_SDK_INSTALL_DIR:-}" ]; then
	echo "env.sh: set ZEPHYR_SDK_INSTALL_DIR to a Zephyr SDK with m68k-zephyr-elf" >&2
else
	export ZEPHYR_SDK_INSTALL_DIR
	export PATH="$ZEPHYR_SDK_INSTALL_DIR/gnu/m68k-zephyr-elf/bin:$PATH"
fi

export SNOW_HEADLESS="${SNOW_HEADLESS:-$ZEPHYR_ON_MAC/emu/bin/snow-headless}"
export ZOM_ROM_DIR="${ZOM_ROM_DIR:-$ZEPHYR_ON_MAC/emu/roms}"
export ZOM_LOGS="${ZOM_LOGS:-$ZEPHYR_ON_MAC/build/logs}"
mkdir -p "$ZOM_LOGS"

# Outside a west workspace (plain CMake), point Zephyr at this module:
#   export ZEPHYR_EXTRA_MODULES="$ZEPHYR_ON_MAC"
# Inside the workspace, west finds it as the manifest repository; setting
# it here as well would register the module twice.
