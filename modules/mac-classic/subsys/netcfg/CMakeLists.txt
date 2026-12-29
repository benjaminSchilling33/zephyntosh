# SPDX-License-Identifier: Apache-2.0
zephyr_sources_ifdef(CONFIG_MAC_NET_STATIC_IPV4 mac_netcfg.c)
zephyr_sources_ifdef(CONFIG_MAC_NET_DNS_SHELL mac_dns_shell.c)
