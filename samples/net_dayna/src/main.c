/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * DaynaPORT bring-up: start DHCPv4 on the DaynaPORT interface and report
 * the lease. Use the shell on the modem port for the rest:
 *   scsi scan | dayna status | dayna wifi info|scan|join | net ping <gw>
 */

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/dhcpv4.h>
#include <mac/daynaport.h>

static const struct device *const dayna = DEVICE_DT_GET(DT_NODELABEL(dayna));
static struct net_mgmt_event_callback mgmt_cb;

static void on_event(struct net_mgmt_event_callback *cb, uint64_t ev, struct net_if *iface)
{
	char buf[NET_IPV4_ADDR_LEN], buf2[NET_IPV4_ADDR_LEN];

	ARG_UNUSED(cb);
	if (ev != NET_EVENT_IPV4_DHCP_BOUND) {
		return;
	}
	printk("DHCP bound: %s (server %s); try 'net ping'\n",
	       net_addr_ntop(NET_AF_INET, &iface->config.dhcpv4.requested_ip, buf, sizeof(buf)),
	       net_addr_ntop(NET_AF_INET, &iface->config.dhcpv4.server_id, buf2, sizeof(buf2)));
}

int main(void)
{
	struct net_if *iface = net_if_lookup_by_dev(dayna);
	struct dayna_status st;

	if (iface == NULL) {
		printk("no DaynaPORT interface\n");
		return 0;
	}
	dayna_get_status(dayna, &st);
	printk("DaynaPORT: %s, SCSI ID %u, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
	       st.present ? "found" : "not found (retrying)", st.scsi_id, st.mac[0], st.mac[1],
	       st.mac[2], st.mac[3], st.mac[4], st.mac[5]);

	net_mgmt_init_event_callback(&mgmt_cb, on_event, NET_EVENT_IPV4_DHCP_BOUND);
	net_mgmt_add_event_callback(&mgmt_cb);
	net_dhcpv4_start(iface);
	return 0;
}
