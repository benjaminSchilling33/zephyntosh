/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * dayna status | wifi [info] | wifi scan | wifi join <ssid> [key] [channel]
 */

#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#if defined(CONFIG_NET_DHCPV4)
#include <zephyr/net/dhcpv4.h>
#endif
#include <mac/daynaport.h>

#define DAYNA_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(dayna_scsi_link)

static const struct device *dayna_dev(const struct shell *sh)
{
#if DT_NODE_EXISTS(DAYNA_NODE)
	const struct device *dev = DEVICE_DT_GET(DAYNA_NODE);

	if (device_is_ready(dev)) {
		return dev;
	}
#endif
	shell_error(sh, "no DaynaPORT device");
	return NULL;
}

static void print_net(const struct shell *sh, const struct dayna_wifi_net *n)
{
	shell_print(sh, "  %-32s %02x:%02x:%02x:%02x:%02x:%02x  ch %2u  %4d dBm  %s",
		    n->ssid[0] ? n->ssid : "(none)", n->bssid[0], n->bssid[1], n->bssid[2],
		    n->bssid[3], n->bssid[4], n->bssid[5], n->channel, n->rssi,
		    (n->flags & DAYNA_WIFI_FLAG_AUTH) ? "secured" : "open");
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = dayna_dev(sh);
	struct dayna_status st;

	if (dev == NULL) {
		return -ENODEV;
	}
	dayna_get_status(dev, &st);
	shell_print(sh, "present %d enabled %d carrier %d wifi-cmds %d id %u rev %s",
		    st.present, st.enabled, st.carrier, st.wifi_supported, st.scsi_id,
		    st.revision);
	shell_print(sh, "mac %02x:%02x:%02x:%02x:%02x:%02x", st.mac[0], st.mac[1], st.mac[2],
		    st.mac[3], st.mac[4], st.mac[5]);
	shell_print(sh, "rx %u pkts %u B, tx %u pkts %u B", st.cnt.rx_packets, st.cnt.rx_bytes,
		    st.cnt.tx_packets, st.cnt.tx_bytes);
	shell_print(sh, "rx bcast/mcast %u, unicast to us %u, unicast other %u, arp %u; tx arp %u",
		    st.cnt.rx_bcast, st.cnt.rx_ucast_own, st.cnt.rx_ucast_other, st.cnt.rx_arp,
		    st.cnt.tx_arp);
	shell_print(sh, "errors rx %u tx %u frame %u crc %u dropped %u", st.cnt.rx_errors,
		    st.cnt.tx_errors, st.cnt.rx_frame_errors, st.cnt.rx_crc_errors,
		    st.cnt.rx_dropped);
	shell_print(sh, "reads %u empty %u multi %u max/read %u reenables %u", st.cnt.reads,
		    st.cnt.empty_reads, st.cnt.multi_reads, st.cnt.max_per_read,
		    st.cnt.reenables);
	return 0;
}

/* RSSI (dBm) -> 0..5 bars and a word, roughly like common WiFi UIs. */
static int rssi_bars(int rssi)
{
	if (rssi == 0 || rssi < -90) {
		return 0;
	}
	if (rssi >= -55) {
		return 5;
	}
	if (rssi >= -63) {
		return 4;
	}
	if (rssi >= -70) {
		return 3;
	}
	if (rssi >= -78) {
		return 2;
	}
	return 1;
}

static const char *const bar_words[] = {"none", "very weak", "weak", "fair", "good",
					"excellent"};

static void print_ipv4(const struct shell *sh, const struct device *dev)
{
#if defined(CONFIG_NET_IPV4)
	struct net_if *iface = net_if_lookup_by_dev(dev);
	struct net_if_ipv4 *ipv4;
	char buf[NET_INET_ADDRSTRLEN], mask[NET_INET_ADDRSTRLEN];
	bool any = false;

	if (iface == NULL) {
		shell_print(sh, "IPv4      (no network interface)");
		return;
	}
	shell_print(sh, "Interface %d, link %s", net_if_get_by_iface(iface),
		    net_if_is_up(iface) ? "up" : "down");
	uint32_t a = 0U, m = 0U, g = 0U;

	ipv4 = iface->config.ip.ipv4;
	if (ipv4 != NULL) {
		ARRAY_FOR_EACH_PTR(ipv4->unicast, u) {
			if (!u->ipv4.is_used) {
				continue;
			}
			net_addr_ntop(NET_AF_INET, &u->ipv4.address.in_addr, buf, sizeof(buf));
			net_addr_ntop(NET_AF_INET, &u->netmask, mask, sizeof(mask));
			shell_print(sh, "IPv4      %s / %s  (%s)", buf, mask,
				    net_addr_type2str(u->ipv4.addr_type));
			a = sys_be32_to_cpu(u->ipv4.address.in_addr.s_addr);
			m = sys_be32_to_cpu(u->netmask.s_addr);
			any = true;
			break;
		}
		g = sys_be32_to_cpu(ipv4->gw.s_addr);
		net_addr_ntop(NET_AF_INET, &ipv4->gw, buf, sizeof(buf));
	}
	if (!any) {
		shell_print(sh, "IPv4      (no address yet)");
	} else {
		uint32_t net = a & m, bc = a | ~m;
		uint32_t hosts = (~m > 1U) ? ~m - 1U : 0U;

		shell_print(sh, "Subnet    %u.%u.%u.%u/%d, hosts %u.%u.%u.%u-%u.%u.%u.%u (%u), "
			    "broadcast %u.%u.%u.%u", net >> 24, (net >> 16) & 0xffU,
			    (net >> 8) & 0xffU, net & 0xffU, 32 - __builtin_popcount(~m),
			    (net + 1U) >> 24, ((net + 1U) >> 16) & 0xffU, ((net + 1U) >> 8) & 0xffU,
			    (net + 1U) & 0xffU, (bc - 1U) >> 24, ((bc - 1U) >> 16) & 0xffU,
			    ((bc - 1U) >> 8) & 0xffU, (bc - 1U) & 0xffU, hosts, bc >> 24,
			    (bc >> 16) & 0xffU, (bc >> 8) & 0xffU, bc & 0xffU);
	}
	shell_print(sh, "Gateway   %s", (ipv4 != NULL && g != 0U) ? buf : "(none)");
	if (any && g != 0U && (g & m) != (a & m)) {
		shell_print(sh, "          WARNING: gateway is outside the subnet - fix address or "
			    "netmask");
	}
#if defined(CONFIG_NET_DHCPV4)
	shell_print(sh, "DHCPv4    %s", net_dhcpv4_state_name(iface->config.dhcpv4.state));
#endif
#else
	ARG_UNUSED(sh);
	ARG_UNUSED(dev);
#endif
}

static int cmd_wifi_info(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = dayna_dev(sh);
	struct dayna_wifi_net n;
	struct dayna_status st;
	int ret, bars;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (dev == NULL) {
		return -ENODEV;
	}
	dayna_get_status(dev, &st);
	ret = dayna_wifi_info(dev, &n);
	if (ret < 0) {
		shell_print(sh, "WiFi      no WiFi info from the device (%d)%s", ret,
			    st.wifi_supported ? "" : " - not a BlueSCSI WiFi (emulator?)");
	} else if (n.ssid[0] == '\0') {
		shell_print(sh, "WiFi      NOT connected (check bluescsi.ini / 'dayna wifi join')");
	} else if (n.rssi == 0 && (n.bssid[0] | n.bssid[1] | n.bssid[2] | n.bssid[3] |
				   n.bssid[4] | n.bssid[5]) == 0U) {
		/*
		 * The CYW43 reports the configured SSID even when it is not
		 * associated. The BSSID alone is not reliable (it reads as
		 * zero on some firmware while associated), so only no BSSID
		 * and no RSSI together count as "not associated". The
		 * BlueSCSI firmware gives up reconnecting after 5 attempts
		 * (about 5 minutes) until a power cycle or a join command.
		 */
		shell_print(sh, "WiFi      probably NOT associated with \"%s\" (no BSSID, no"
			    " signal)", n.ssid);
		shell_print(sh, "          Make the network visible (a phone hotspot: open its"
			    " settings page), then");
		shell_print(sh, "          dayna wifi join \"<ssid>\" <password>   or power-cycle"
			    " the Mac");
	} else {
		bars = rssi_bars(n.rssi);
		shell_print(sh, "WiFi      connected to \"%s\"", n.ssid);
		shell_print(sh, "Signal    %d dBm  [%.*s%.*s]  %s", n.rssi, bars, "#####",
			    5 - bars, ".....", bar_words[bars]);
		shell_print(sh, "Channel   %u", n.channel);
		shell_print(sh, "BSSID     %02x:%02x:%02x:%02x:%02x:%02x%s", n.bssid[0], n.bssid[1],
			    n.bssid[2], n.bssid[3], n.bssid[4], n.bssid[5],
			    (n.bssid[0] | n.bssid[1] | n.bssid[2] | n.bssid[3] | n.bssid[4] |
			     n.bssid[5]) == 0U ? "  (not reported by the firmware)" : "");
		shell_print(sh, "Security  %s",
			    (n.flags & DAYNA_WIFI_FLAG_AUTH) ? "secured (WPA/WPA2)" : "open");
	}
	shell_print(sh, "Adapter   DaynaPORT SCSI ID %u, MAC %02x:%02x:%02x:%02x:%02x:%02x, "
		    "carrier %s", st.scsi_id, st.mac[0], st.mac[1], st.mac[2], st.mac[3],
		    st.mac[4], st.mac[5], st.carrier ? "on" : "off");
	print_ipv4(sh, dev);
	shell_print(sh, "Traffic   rx %u pkts, tx %u pkts, errors rx %u tx %u", st.cnt.rx_packets,
		    st.cnt.tx_packets, st.cnt.rx_errors, st.cnt.tx_errors);
	return 0;
}

static int cmd_wifi_scan(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = dayna_dev(sh);
	static struct dayna_wifi_net nets[DAYNA_WIFI_MAX_NETS];
	int n;

	if (dev == NULL) {
		return -ENODEV;
	}
	shell_print(sh, "scanning...");
	n = dayna_wifi_scan(dev, nets, ARRAY_SIZE(nets), K_SECONDS(15));
	if (n < 0) {
		shell_error(sh, "scan failed: %d", n);
		return n;
	}
	for (int i = 0; i < n; i++) {
		print_net(sh, &nets[i]);
	}
	shell_print(sh, "%d network(s)", n);
	return 0;
}

static int cmd_wifi_join(const struct shell *sh, size_t argc, char **argv)
{
	const struct device *dev = dayna_dev(sh);
	const char *key = argc > 2 ? argv[2] : "";
	uint8_t ch = argc > 3 ? (uint8_t)atoi(argv[3]) : 0;
	int ret;

	if (dev == NULL) {
		return -ENODEV;
	}
	ret = dayna_wifi_join(dev, argv[1], key, ch);
	if (ret < 0) {
		shell_error(sh, "join failed: %d", ret);
		return ret;
	}
	shell_print(sh, "join requested (asynchronous); check 'dayna wifi info'");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(dayna_wifi_cmds,
	SHELL_CMD(info, NULL, "connected network, signal, IPv4 (same as 'dayna wifi')",
		  cmd_wifi_info),
	SHELL_CMD(scan, NULL, "scan for networks", cmd_wifi_scan),
	SHELL_CMD_ARG(join, NULL, "join <ssid> [key] [channel]", cmd_wifi_join, 2, 2),
	SHELL_SUBCMD_SET_END);

SHELL_STATIC_SUBCMD_SET_CREATE(dayna_cmds,
	SHELL_CMD(status, NULL, "driver status and counters", cmd_status),
	SHELL_CMD(wifi, &dayna_wifi_cmds, "BlueSCSI WiFi: connected network (info/scan/join)",
		  cmd_wifi_info),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(dayna, &dayna_cmds, "DaynaPORT (BlueSCSI) commands", NULL);
