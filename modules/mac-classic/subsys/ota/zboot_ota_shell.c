/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Shell: ota status | ota confirm | ota punch <ipv4> <port>
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/dfu/mcuboot.h>

#ifdef CONFIG_MCUMGR_TRANSPORT_UDP
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#endif

#include "zboot_ota.h"

static const char *swap_name(int t)
{
	switch (t) {
	case BOOT_SWAP_TYPE_NONE:
		return "none";
	case BOOT_SWAP_TYPE_TEST:
		return "test (slot1 pending)";
	case BOOT_SWAP_TYPE_PERM:
		return "perm (slot1 pending)";
	case BOOT_SWAP_TYPE_REVERT:
		return "revert (running image not confirmed)";
	default:
		return "?";
	}
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	struct zboot_ota_info in;
	int rc = zboot_ota_status(&in);

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "running area %c, swap state %s", in.running_area == 1 ? 'B' : 'A',
		    swap_name(in.swap_type));
	if (rc != 0 || !in.bcb_valid) {
		shell_print(sh, "boot control block: none (ZBoot uses its header)");
		return 0;
	}
	shell_print(sh, "BCB seq %u flags %x%s%s%s", in.bcb.seq, in.bcb.flags,
		    (in.bcb.flags & ZBOOT_BCB_F_TRIAL) ? " trial" : "",
		    (in.bcb.flags & ZBOOT_BCB_F_TRIED) ? " tried" : "",
		    (in.bcb.flags & ZBOOT_BCB_F_REVERTED) ? " reverted" : "");
	shell_print(sh, "  primary  block %u len %u sum %08x", in.bcb.primary.block,
		    in.bcb.primary.len, in.bcb.primary.sum);
	shell_print(sh, "  fallback block %u len %u sum %08x", in.bcb.fallback.block,
		    in.bcb.fallback.len, in.bcb.fallback.sum);
	return 0;
}

static int cmd_confirm(const struct shell *sh, size_t argc, char **argv)
{
	int rc = zboot_ota_confirm();

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (rc) {
		shell_error(sh, "confirm failed: %d", rc);
	} else {
		shell_print(sh, "confirmed");
	}
	return rc;
}

#ifdef CONFIG_MCUMGR_TRANSPORT_UDP
/*
 * Send one datagram from the SMP port to <ip>:<port>. Behind a NAT that
 * does not forward inbound UDP (e.g. the Snow emulator), this opens the
 * mapping a host-side relay then uses to reach the SMP server.
 */
static int cmd_punch(const struct shell *sh, size_t argc, char **argv)
{
	struct net_if *iface = net_if_get_default();
	struct net_in_addr *own = iface ? net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED)
					: NULL;
	struct net_sockaddr_in src = {.sin_family = NET_AF_INET,
				      .sin_port = net_htons(CONFIG_MCUMGR_TRANSPORT_UDP_PORT)};
	struct net_sockaddr_in dst = {.sin_family = NET_AF_INET,
				      .sin_port = net_htons((uint16_t)atoi(argv[2]))};
	int one = 1;
	int s, rc;

	ARG_UNUSED(argc);
	if (own == NULL) {
		shell_error(sh, "no IPv4 address");
		return -ENETDOWN;
	}
	if (zsock_inet_pton(NET_AF_INET, argv[1], &dst.sin_addr) != 1) {
		shell_error(sh, "bad address");
		return -EINVAL;
	}
	src.sin_addr = *own;
	s = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);
	if (s < 0) {
		return -errno;
	}
	rc = zsock_setsockopt(s, ZSOCK_SOL_SOCKET, ZSOCK_SO_REUSEADDR, &one, sizeof(one));
	if (rc == 0) {
		rc = zsock_bind(s, (struct net_sockaddr *)&src, sizeof(src));
	}
	if (rc == 0) {
		rc = zsock_sendto(s, "smp", 3, 0, (struct net_sockaddr *)&dst, sizeof(dst));
		rc = rc < 0 ? rc : 0;
	}
	if (rc < 0) {
		rc = -errno;
		shell_error(sh, "punch failed: %d", rc);
	} else {
		shell_print(sh, "sent from port %d to %s:%s", CONFIG_MCUMGR_TRANSPORT_UDP_PORT,
			    argv[1], argv[2]);
	}
	zsock_close(s);
	return rc;
}
#endif

SHELL_STATIC_SUBCMD_SET_CREATE(ota_cmds,
	SHELL_CMD(status, NULL, "Boot slots and update state", cmd_status),
	SHELL_CMD(confirm, NULL, "Confirm the running (test) image", cmd_confirm),
#ifdef CONFIG_MCUMGR_TRANSPORT_UDP
	SHELL_CMD_ARG(punch, NULL, "<ipv4> <port>: UDP from the SMP port (NAT hole)",
		      cmd_punch, 3, 0),
#endif
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(ota, &ota_cmds, "MCUmgr OTA on the ZBoot disk", NULL);
