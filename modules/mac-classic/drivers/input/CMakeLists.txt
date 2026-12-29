# SPDX-License-Identifier: Apache-2.0
zephyr_library()
zephyr_library_sources_ifdef(CONFIG_INPUT_ADB_KBD input_adb_kbd.c)
zephyr_library_sources_ifdef(CONFIG_INPUT_ADB_MOUSE input_adb_mouse.c)
zephyr_library_sources_ifdef(CONFIG_INPUT_ADB_KEYMAP input_adb_keymap.c)
