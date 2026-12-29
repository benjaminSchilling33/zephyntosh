# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
# zephyr-mac: configuration only. The drivers and the features (opencode
# terminal, games, zweb, OTA, ...) live in the mac-classic module
# (repository root), which west adds automatically; prj.conf and
# boards/*.conf switch them on.
# MCUmgr OTA over the network (ota.conf) on the compact Macs.
option(ZOM_OTA "MCUmgr OTA updates (ota.conf) on mac_classic / mac_se" ON)
if(ZOM_OTA AND "${BOARD}" MATCHES "^mac_(classic|se)")
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/ota.conf)
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zephyr_mac)
target_sources(app PRIVATE src/main.c)
