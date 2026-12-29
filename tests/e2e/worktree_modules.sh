# SPDX-License-Identifier: Apache-2.0
#
# Sourced by the e2e scripts: sets the array zom_cmake_modules to
# (-DZEPHYR_MODULES=...) when $ZEPHYR_ON_MAC is a git worktree outside the
# west workspace (the manifest still points at the main checkout), so that
# this tree's mac-classic module is built with the workspace's other
# modules. zcbor and mcuboot (MCUmgr) are added from their west paths if the
# workspace manifest does not list them yet, and fatfs from
# $ZOM_FATFS_MODULE or its west path. Empty in the main checkout.

zom_cmake_modules=()
_zom_wlist() { (cd "$ZEPHYR_BASE" && west list -f '{abspath}' "$@"); }
_zom_manifest="$(_zom_wlist manifest 2>/dev/null || true)"
if [ -n "$_zom_manifest" ] && [ "$(realpath "$_zom_manifest")" != "$(realpath "$ZEPHYR_ON_MAC")" ]; then
	_zom_top="$(cd "$ZEPHYR_BASE" && west topdir)"
	_zom_mods="$ZEPHYR_ON_MAC"
	for _p in $(_zom_wlist 2>/dev/null) "$_zom_top/modules/lib/zcbor" "$_zom_top/bootloader/mcuboot" \
		"${ZOM_FATFS_MODULE:-$_zom_top/modules/fs/fatfs}"; do
		[ -f "$_p/zephyr/module.yml" ] || continue
		[ "$(realpath "$_p")" = "$(realpath "$_zom_manifest")" ] && continue
		case ";$_zom_mods;" in *";$_p;"*) continue ;; esac
		_zom_mods="$_zom_mods;$_p"
	done
	zom_cmake_modules=("-DZEPHYR_MODULES=$_zom_mods")
fi
