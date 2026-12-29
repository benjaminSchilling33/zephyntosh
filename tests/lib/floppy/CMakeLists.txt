# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# Floppy formats (modules/mac-classic/lib/floppy: <mac/floppy.h>, <mac/hfs.h>)
# from the mac-classic module (repository root).
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(floppy_codec_tests)
target_sources(app PRIVATE src/test_gcr.c src/test_geometry.c src/test_mfm.c src/test_mfm_tracks.c
                   src/test_hfs.c)

# A 64K HFS test volume made by tests/common/floppy_images.py, as a C array
find_package(Python3 REQUIRED)
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
set(hfs_img ${CMAKE_CURRENT_BINARY_DIR}/hfs64.img)
add_custom_command(
  OUTPUT ${hfs_img}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../../common/floppy_images.py
          hfs 64K ${hfs_img} --name "Zephyr Test"
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../common/floppy_images.py
)
generate_inc_file_for_target(app ${hfs_img} ${gen_dir}/hfs64.img.inc)
