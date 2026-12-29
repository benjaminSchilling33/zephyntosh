# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(eth_daynaport.c daynaport_proto.c)
zephyr_library_sources_ifdef(CONFIG_ETH_DAYNAPORT_SHELL daynaport_shell.c)
