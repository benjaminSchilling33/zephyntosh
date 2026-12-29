# SPDX-License-Identifier: Apache-2.0
zephyr_sources_ifdef(CONFIG_SHELL_BACKEND_MAC shell_mac.c)
zephyr_sources_ifdef(CONFIG_MAC_SHELL_CMDS mac_cmds.c)
zephyr_sources_ifdef(CONFIG_MAC_SHELL_TEXTBENCH textbench.c)
