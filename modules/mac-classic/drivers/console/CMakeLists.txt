# SPDX-License-Identifier: Apache-2.0
if(CONFIG_MAC_TEXT_CONSOLE)
  zephyr_library_named(mac_text_console)
  zephyr_library_sources(mactext.c mactext_render.c mactext_font_6x10.c)
  # Text output is a hot path on the 7.83 MHz 68000: optimise for speed in
  # -Os builds too (the last -O option wins). The shadow buffer helpers must
  # not be turned back into calls to picolibc's byte-wise memmove/memset.
  set_source_files_properties(mactext.c mactext_render.c PROPERTIES
    COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns")
endif()
