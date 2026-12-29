/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * `netcfg dns [a.b.c.d]`: show or set the DNS server at run time. The boot
 * default comes from CONFIG_DNS_SERVER1 (mac_classic: the gateway,
 * emulator: Snow's NAT); with DHCPv4 the lease's DNS server is used too.
 */

#include <stdio.h>
#include <zephyr/net/dns_resolve.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/shell/shell.h>

static int cmd_dns(const struct shell *sh, size_t argc, char **argv)
{
	struct dns_resolve_context *ctx = dns_resolve_get_default();
	int n = 0;

	if (argc >= 2) {
		struct net_in_addr a;
		const char *servers[2] = {argv[1], NULL};
		int ret;

		if (net_addr_pton(NET_AF_INET, argv[1], &a) != 0) {
			shell_error(sh, "not an IPv4 address: %s", argv[1]);
			return -EINVAL;
		}
		ret = dns_resolve_reconfigure(ctx, servers, NULL, DNS_SOURCE_MANUAL);
		if (ret < 0) {
			shell_error(sh, "cannot set DNS server %s (%d)", argv[1], ret);
			return ret;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(ctx->servers); i++) {
		const struct net_sockaddr *sa = &ctx->servers[i].dns_server;
		char s[NET_INET_ADDRSTRLEN];

		if (sa->sa_family != NET_AF_INET) {
			continue;
		}
		net_addr_ntop(NET_AF_INET, &net_sin(sa)->sin_addr, s, sizeof(s));
		shell_print(sh, "DNS server %s", s);
		n++;
	}
	if (n == 0) {
		shell_print(sh, "no DNS server (netcfg dns a.b.c.d sets one)");
	}
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(netcfg_cmds,
	SHELL_CMD_ARG(dns, NULL, "show or set the DNS server: netcfg dns [a.b.c.d]", cmd_dns, 1, 1),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(netcfg, &netcfg_cmds, "Network settings", NULL);
