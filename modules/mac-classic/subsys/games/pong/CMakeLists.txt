# SPDX-License-Identifier: Apache-2.0
# zpong: logic (portable, unit-tested) + Mac screen/keyboard runtime
if(CONFIG_MAC_PONG_CORE)
  zephyr_library_named(mac_pong)
  zephyr_library_sources(pong_core.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_PONG pong_draw.c pong_shell.c)
  # The per-frame blits are the hot path on the 7.83 MHz 68000: optimise
  # them for speed in -Os builds too (the last -O option wins).
  set_source_files_properties(pong_draw.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
