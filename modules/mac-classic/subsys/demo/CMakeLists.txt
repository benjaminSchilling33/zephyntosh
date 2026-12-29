# SPDX-License-Identifier: Apache-2.0
# zdemo: math (portable, unit-tested) + Mac screen/keyboard runtime
if(CONFIG_MAC_DEMO_CORE)
  zephyr_library_named(mac_demo)
  zephyr_library_sources(demo_core.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_DEMO demo_draw.c demo_fx.c demo_shell.c)
  # Every effect is a hot loop on the 7.83 MHz 68000: optimise for speed in
  # -Os builds too (the last -O option wins).
  set_source_files_properties(demo_core.c demo_draw.c demo_fx.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
