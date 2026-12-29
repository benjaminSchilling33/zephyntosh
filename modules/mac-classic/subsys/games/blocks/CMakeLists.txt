# SPDX-License-Identifier: Apache-2.0
# zblocks: logic (portable, unit-tested) + Mac screen/keyboard runtime
if(CONFIG_MAC_BLOCKS_CORE)
  zephyr_library_named(mac_blocks)
  zephyr_library_sources(blocks_core.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_BLOCKS blocks_draw.c blocks_shell.c)
  # Cell blits, the well diff and the autopilot search are the hot paths on
  # the 7.83 MHz 68000: optimise them for speed in -Os builds too (the last
  # -O option wins).
  set_source_files_properties(blocks_draw.c blocks_core.c blocks_shell.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
