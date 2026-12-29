# SPDX-License-Identifier: Apache-2.0

if(CONFIG_ZBOOT_OTA)
  zephyr_library()
  zephyr_library_sources(zboot_ota.c)
  zephyr_library_sources_ifdef(CONFIG_ZBOOT_OTA_SHELL zboot_ota_shell.c)
  zephyr_library_sources_ifdef(CONFIG_ZBOOT_OTA_OVERLAY ota_overlay.c)
  zephyr_library_link_libraries(MCUBOOT_BOOTUTIL)
endif()
