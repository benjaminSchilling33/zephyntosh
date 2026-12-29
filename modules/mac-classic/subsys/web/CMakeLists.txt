# SPDX-License-Identifier: Apache-2.0
# zweb: protocol/page core (portable, unit-tested) + Mac screen runtime
if(CONFIG_MAC_WEB_CORE)
  zephyr_library_named(mac_web)
  zephyr_library_sources(web_core.c)
  zephyr_library_sources_ifdef(CONFIG_MAC_WEB web_shell.c)
endif()
