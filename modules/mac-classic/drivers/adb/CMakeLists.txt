# SPDX-License-Identifier: Apache-2.0
zephyr_library()
zephyr_library_sources_ifdef(CONFIG_ADB_MAC_VIA adb_mac_via.c)
zephyr_library_sources_ifdef(CONFIG_ADB_VIA_EMUL adb_via_emul.c)
