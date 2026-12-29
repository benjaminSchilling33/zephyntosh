# SPDX-License-Identifier: Apache-2.0
# zsnake: logic (portable, unit-tested) + Mac screen/keyboard runtime
if(CONFIG_MAC_SNAKE_CORE)
  zephyr_library_named(mac_snake)
  zephyr_library_sources(snake_core.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_SNAKE snake_draw.c snake_shell.c)
  # The step logic and the cell blits are the hot path on the 7.83 MHz
  # 68000: optimise them for speed in -Os builds too (the last -O wins).
  set_source_files_properties(snake_core.c snake_draw.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
