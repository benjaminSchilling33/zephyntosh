# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The mac-classic module (repository root) comes from the west workspace.
get_filename_component(FAKE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../common/fake ABSOLUTE)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(daynaport_e2e_test)

target_include_directories(app PRIVATE ${FAKE_DIR})
target_sources(app PRIVATE
  src/main.c
  ${FAKE_DIR}/fake_ncr5380.c
  ${FAKE_DIR}/fake_dayna.c
  ${FAKE_DIR}/fake_peer.c
)
