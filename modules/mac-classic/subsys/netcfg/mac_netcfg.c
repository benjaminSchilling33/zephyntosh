/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Static IPv4 configuration of the default interface at boot
 * (CONFIG_MAC_NET_STATIC_IPV4); the DHCPv4 client is not started.
 * The netmask must be contiguous and the gateway inside the subnet;
 * mistakes are reported on the screen. With CONFIG_NET_IPV4_ROUTE a
 * default route 0.0.0.0/0 via the gateway is added to the route table.
 */

#include <stdint.h>
#include <zephyr/init.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>

static int parse(const char *what, const char *str, struct net_in_addr *out)
{
	if (net_addr_pton(NET_AF_INET, str, out) != 0) {
		printk("netcfg: invalid %s \"%s\"\n", what, str);
		return -EINVAL;
	}
	return 0;
}

/* Prefix length of a contiguous netmask (host order), or -1. */
static int mask_prefix(uint32_t m)
{
	uint32_t inv = ~m;

	if ((inv & (inv + 1U)) != 0U) {
		return -1;
	}
	return 32 - __builtin_popcount(inv);
}

static int mac_netcfg_init(void)
{
	struct net_if *iface = net_if_get_default();
	struct net_in_addr addr, mask, gw;
	uint32_t a, m, g;
	int prefix;
	bool have_gw = false;

	if (iface == NULL) {
		printk("netcfg: no network interface\n");
		return 0;
	}
	if (parse("address", CONFIG_MAC_NET_STATIC_IPV4_ADDR, &addr) != 0 ||
	    parse("netmask", CONFIG_MAC_NET_STATIC_IPV4_NETMASK, &mask) != 0) {
		return 0;
	}
	a = sys_be32_to_cpu(addr.s_addr);
	m = sys_be32_to_cpu(mask.s_addr);
	prefix = mask_prefix(m);
	if (prefix < 0) {
		printk("netcfg: WARNING netmask %s is not contiguous\n",
		       CONFIG_MAC_NET_STATIC_IPV4_NETMASK);
	} else if (prefix < 31 && ((a & ~m) == 0U || (a & ~m) == ~m)) {
		printk("netcfg: WARNING %s is the network or broadcast address of /%d\n",
		       CONFIG_MAC_NET_STATIC_IPV4_ADDR, prefix);
	}

	if (net_if_ipv4_addr_add(iface, &addr, NET_ADDR_MANUAL, 0) == NULL) {
		printk("netcfg: cannot add %s\n", CONFIG_MAC_NET_STATIC_IPV4_ADDR);
		return 0;
	}
	(void)net_if_ipv4_set_netmask_by_addr(iface, &addr, &mask);

	if (sizeof(CONFIG_MAC_NET_STATIC_IPV4_GW) > 1U &&
	    parse("gateway", CONFIG_MAC_NET_STATIC_IPV4_GW, &gw) == 0) {
		g = sys_be32_to_cpu(gw.s_addr);
		if ((g & m) != (a & m)) {
			printk("netcfg: WARNING gateway %s is outside %s/%s - "
			       "nothing beyond the subnet is reachable\n",
			       CONFIG_MAC_NET_STATIC_IPV4_GW, CONFIG_MAC_NET_STATIC_IPV4_ADDR,
			       CONFIG_MAC_NET_STATIC_IPV4_NETMASK);
		}
		net_if_ipv4_set_gw(iface, &gw);
		have_gw = true;
	}

	if (IS_ENABLED(CONFIG_NET_IPV4_ROUTE) && have_gw) {
		struct net_in_addr any = {0};
		int ret = net_if_ipv4_route_add(iface, &any, 0, &gw, UINT32_MAX);

		if (ret != 0) {
			printk("netcfg: default route via %s failed (%d)\n",
			       CONFIG_MAC_NET_STATIC_IPV4_GW, ret);
		}
	}
	return 0;
}

/* After the network stack and the DaynaPORT driver, before the shell (99). */
SYS_INIT(mac_netcfg_init, APPLICATION, 90);
