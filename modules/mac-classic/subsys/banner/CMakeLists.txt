# SPDX-License-Identifier: Apache-2.0
zephyr_sources_ifdef(CONFIG_MAC_BOOT_BANNER boot_banner.c)
zephyr_sources_ifdef(CONFIG_MAC_BOOT_LOGO zephyr_logo.c)
