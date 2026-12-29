# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# mactext glyph renderer (modules/mac-classic/drivers/console/mactext_render.c)
# against a pixel-by-pixel reference.
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(mactext_render_tests)
set(CONSOLE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../modules/mac-classic/drivers/console)
target_include_directories(app PRIVATE ${CONSOLE_DIR})
target_sources(app PRIVATE src/test_render.c ${CONSOLE_DIR}/mactext_render.c
  ${CONSOLE_DIR}/mactext_font_6x10.c)
