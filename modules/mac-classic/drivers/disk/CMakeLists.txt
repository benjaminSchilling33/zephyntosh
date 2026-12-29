# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(disk_swim.c)
zephyr_library_sources_ifdef(CONFIG_SWIM_FLOPPY_SHELL disk_swim_shell.c)
if(CONFIG_SWIM_FLOPPY_FATFS)
  # FATFS (ff.h) for the shell's FAT mount
  zephyr_library_link_libraries(ELMFAT)
endif()
# The sector loops poll the SWIM every few microseconds on the 7.83 MHz
# 68000: optimise for speed in -Os builds too (the last -O option wins).
set_source_files_properties(disk_swim.c PROPERTIES COMPILE_OPTIONS "-O2")
