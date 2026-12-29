# SPDX-License-Identifier: Apache-2.0

zephyr_sources(soc.c)
zephyr_include_directories(.)

# The 68000 traps on misaligned word/long accesses. The arch (zephyr patch
# 0005) builds 68000 code with -mstrict-align; store merging is safe under
# strict alignment (docs/patches.md, "Alignment findings"), so no
# extra flags are needed here.

# The arch fixes (zephyr/patches.yml) are required on real 68000 hardware:
# without patch 0004 an odd .rodata size gives an odd boot SSP.
file(STRINGS ${ZEPHYR_BASE}/include/zephyr/arch/m68k/linker.ld _mac68k_arch_fix
     REGEX "m68k: TLS block starts on an odd address")
if(NOT _mac68k_arch_fix)
  message(FATAL_ERROR "mac68k: ${ZEPHYR_BASE} lacks the m68k arch fixes "
                      "(zephyr/patches.yml); run 'west patch apply'")
endif()

# Vector table at physical 0 (no VBR on the 68000), image below 0x3F0000.
zephyr_linker_sources(SECTIONS mac68k_asserts.ld)

set(SOC_LINKER_SCRIPT ${ZEPHYR_BASE}/include/zephyr/arch/m68k/linker.ld CACHE INTERNAL "")

# Post-build: ZBoot loader + bootable SCSI disk image (zephyr-mac.hda).
include(${CMAKE_CURRENT_LIST_DIR}/../../../loader/zboot.cmake)
