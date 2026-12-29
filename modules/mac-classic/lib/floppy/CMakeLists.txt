# SPDX-License-Identifier: Apache-2.0
# Macintosh floppy formats and HFS (portable, unit-tested)
if(CONFIG_MAC_FLOPPY_CODEC OR CONFIG_MAC_HFS)
  zephyr_library_named(mac_floppy)
  zephyr_library_sources_ifdef(CONFIG_MAC_FLOPPY_CODEC floppy_codec.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_HFS hfs.c)
  # GCR decode runs between sector reads on the 7.83 MHz 68000: optimise
  # it for speed in -Os builds too (the last -O option wins).
  set_source_files_properties(floppy_codec.c PROPERTIES COMPILE_OPTIONS "-O2")
endif()
