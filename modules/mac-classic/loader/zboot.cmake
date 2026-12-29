# SPDX-License-Identifier: Apache-2.0
#
# Assemble the ZBoot loader and wrap zephyr.elf into a bootable SCSI disk
# image: <build>/zephyr/zephyr-mac.hda (built by default, "ninja zboot_hda"),
# plus zephyr-ota.bin, the same image in MCUboot format for MCUmgr upload.
#
# Included from soc/apple/mac68k/CMakeLists.txt.

set(ZBOOT_SRC_DIR ${CMAKE_CURRENT_LIST_DIR})
set(ZBOOT_OUT     ${PROJECT_BINARY_DIR})
set(ZBOOT_ELF     ${ZBOOT_OUT}/zboot.elf)
set(ZBOOT_BIN     ${ZBOOT_OUT}/zboot.bin)
set(ZBOOT_IMAGE   ${ZBOOT_OUT}/zephyr-image.bin)
set(ZBOOT_HDA     ${ZBOOT_OUT}/zephyr-mac.hda)
set(ZBOOT_OTA     ${ZBOOT_OUT}/zephyr-ota.bin)
set(ZBOOT_KERNEL  ${ZBOOT_OUT}/${CONFIG_KERNEL_BIN_NAME}.elf)

set(ZBOOT_HDA_ARGS "" CACHE STRING
    "Extra arguments for loader/mkdisk.py (e.g. --key-boots-zephyr;--delay;3)")
set(ZBOOT_IMAGE_VERSION "0.0.0" CACHE STRING
    "MCUboot image version of zephyr-ota.bin / slot 0 (MAJOR.MINOR.REV[+BUILD])")

add_custom_command(
  OUTPUT ${ZBOOT_BIN}
  COMMAND ${CMAKE_C_COMPILER} -m68000 -nostdlib -nostartfiles -x assembler-with-cpp
          -Wa,--register-prefix-optional -I${ZBOOT_SRC_DIR}
          -T ${ZBOOT_SRC_DIR}/zboot.ld -Wl,--build-id=none
          ${ZBOOT_SRC_DIR}/zboot.S -o ${ZBOOT_ELF}
  COMMAND ${CMAKE_OBJCOPY} -O binary ${ZBOOT_ELF} ${ZBOOT_BIN}
  DEPENDS ${ZBOOT_SRC_DIR}/zboot.S ${ZBOOT_SRC_DIR}/zboot.ld ${ZBOOT_SRC_DIR}/font6x10.inc
  BYPRODUCTS ${ZBOOT_ELF}
  COMMENT "Assembling ZBoot loader"
  VERBATIM
)

add_custom_command(
  OUTPUT ${ZBOOT_HDA}
  COMMAND ${CMAKE_OBJCOPY} -O binary ${ZBOOT_KERNEL} ${ZBOOT_IMAGE}
  COMMAND ${PYTHON_EXECUTABLE} -I ${ZBOOT_SRC_DIR}/mkdisk.py
          --loader ${ZBOOT_BIN} --image ${ZBOOT_IMAGE} --elf ${ZBOOT_KERNEL}
          --out ${ZBOOT_HDA} --ota-out ${ZBOOT_OTA} --version ${ZBOOT_IMAGE_VERSION}
          ${ZBOOT_HDA_ARGS}
  DEPENDS ${ZBOOT_BIN} ${ZBOOT_KERNEL} ${ZBOOT_SRC_DIR}/mkdisk.py
  BYPRODUCTS ${ZBOOT_IMAGE} ${ZBOOT_OTA}
  COMMENT "Building bootable disk image zephyr-mac.hda and zephyr-ota.bin"
  VERBATIM
)

add_custom_target(zboot_hda ALL DEPENDS ${ZBOOT_HDA})
# The kernel ELF comes from the final link step.
add_dependencies(zboot_hda zephyr_final)
