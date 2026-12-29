/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * End-to-end: the real Zephyr IPv4 stack talks through the DaynaPORT
 * driver, the NCR 5380 driver, the 5380/bus model and the BlueSCSI
 * v2026.08.17 DaynaPORT model to a fake peer that answers ARP, ICMP echo,
 * UDP echo and DHCPv4. Covers M4's "DHCP lease + ping gateway" criteria on
 * native_sim.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/irq.h>
#include <zephyr/ztest.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/icmp.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/socket.h>
#include <mac/scsi.h>
#include <mac/daynaport.h>
#include "fake_scsi.h"

#define SCSI_NODE  DT_NODELABEL(scsi)
#define DAYNA_NODE DT_NODELABEL(dayna)
#define DAYNA_ID   4
#define ECHO_PORT  7
#define LOCAL_PORT 5000

static const struct device *const eth = DEVICE_DT_GET(DAYNA_NODE);
static struct net_if *iface;
static struct fake_dayna fd;

static const uint8_t dev_mac[6] = {0x00, 0x80, 0x19, 0xc0, 0xff, 0xee};
static const struct fake_peer_cfg peer = {
	.mac = {0x02, 0x00, 0x5e, 0x10, 0x00, 0x01},
	.ip = {192, 168, 7, 1},
	.offer_ip = {192, 168, 7, 37},
	.netmask = {255, 255, 255, 0},
	.echo_port = ECHO_PORT,
};

static int fake_setup(void)
{
	fake_bus_init(DT_REG_ADDR_BY_IDX(SCSI_NODE, 0), DT_REG_ADDR_BY_IDX(SCSI_NODE, 1), 4, 1,
		      0x60, 0x01);
	fake_dayna_init(&fd, DAYNA_ID, dev_mac);
	strcpy(fd.cur.ssid, "E2E-Net");
	fd.cur.rssi = -55;
	fd.cur.channel = 6;
	fake_peer_init(&fd, &peer);
	return 0;
}
SYS_INIT(fake_setup, PRE_KERNEL_1, 0);

static void peer_addr(struct net_sockaddr_in *sa, uint16_t port)
{
	memset(sa, 0, sizeof(*sa));
	sa->sin_family = NET_AF_INET;
	sa->sin_port = net_htons(port);
	memcpy(&sa->sin_addr, peer.ip, 4);
}

static void *suite_setup(void)
{
	zassert_true(device_is_ready(eth));
	iface = net_if_lookup_by_dev(eth);
	zassert_not_null(iface);
	return NULL;
}

static void after_each(void *f)
{
	struct fake_bus_stats *s = fake_bus_get_stats();
	struct dayna_status st;

	ARG_UNUSED(f);
	zassert_equal(s->bad_access, 0);
	zassert_equal(s->conflicts, 0);
	zassert_equal(s->undriven, 0);
	zassert_equal(s->dack_errors, 0);
	dayna_get_status(eth, &st);
	zassert_equal(st.cnt.rx_crc_errors, 0);
	zassert_equal(st.cnt.rx_frame_errors, 0);
	zassert_equal(st.cnt.tx_errors, 0);
}

ZTEST_SUITE(daynaport_e2e, NULL, suite_setup, NULL, after_each, NULL);

static bool have_lease(void)
{
	struct net_in_addr *a = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);

	return a != NULL && memcmp(a, peer.offer_ip, 4) == 0;
}

ZTEST(daynaport_e2e, test_00_dhcp_lease)
{
	struct fake_peer_stats *ps = fake_peer_get_stats();

	for (int i = 0; i < 300 && !net_if_is_carrier_ok(iface); i++) {
		k_msleep(10);
	}
	zassert_true(net_if_is_carrier_ok(iface), "carrier from WiFi INFO");

	net_dhcpv4_start(iface);
	for (int i = 0; i < 300 && !have_lease(); i++) {
		k_msleep(100);
	}
	zassert_true(have_lease(), "DHCPv4 lease 192.168.7.37");
	zassert_true(ps->dhcp_discover >= 1);
	zassert_true(ps->dhcp_request >= 1);
}

/* ---------------------------------------------------------------------- */
/* ping                                                                    */

static K_SEM_DEFINE(echo_sem, 0, 1);
static size_t echo_len;

static enum net_verdict echo_reply(struct net_icmp_ctx *ctx, struct net_pkt *pkt,
				   struct net_icmp_ip_hdr *ip_hdr, struct net_icmp_hdr *icmp_hdr,
				   void *user_data)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(ip_hdr);
	ARG_UNUSED(icmp_hdr);
	ARG_UNUSED(user_data);
	echo_len = net_pkt_get_len(pkt);
	k_sem_give(&echo_sem);
	return NET_OK;
}

static int ping_n(int count, size_t payload, int *lost)
{
	struct net_icmp_ctx ctx;
	struct net_sockaddr_in dst;
	int ok = 0;

	zassert_ok(net_icmp_init_ctx(&ctx, NET_AF_INET, NET_ICMPV4_ECHO_REPLY, 0, echo_reply));
	peer_addr(&dst, 0);
	*lost = 0;
	for (int seq = 0; seq < count; seq++) {
		struct net_icmp_ping_params p = {
			.identifier = 0x4d43,
			.sequence = seq,
			.data_size = payload,
		};
		int ret;

		k_sem_reset(&echo_sem);
		ret = net_icmp_send_echo_request(&ctx, iface, (struct net_sockaddr *)&dst, &p,
						 NULL);
		zassert_ok(ret, "send echo %d: %d", seq, ret);
		if (k_sem_take(&echo_sem, K_SECONDS(1)) == 0) {
			ok++;
		} else {
			(*lost)++;
		}
	}
	net_icmp_cleanup_ctx(&ctx);
	return ok;
}

ZTEST(daynaport_e2e, test_10_ping_gateway_100)
{
	struct fake_peer_stats *ps = fake_peer_get_stats();
	uint32_t arp0 = ps->arp_rep;
	int64_t t0 = k_uptime_get();
	int lost;
	int ok = ping_n(100, 56, &lost);

	TC_PRINT("ping: %d/100 replies, %d lost, %lld ms (simulated), ARP replies %u\n", ok,
		 lost, k_uptime_get() - t0, ps->arp_rep - arp0);
	zassert_equal(ok, 100, "100/100 echo replies");
	zassert_true(ps->icmp_echo >= 100);
}

ZTEST(daynaport_e2e, test_11_ping_large)
{
	int lost;

	/* 1472-byte ICMP payload -> 1514-byte frames in both directions */
	zassert_equal(ping_n(10, 1472, &lost), 10);
	zassert_true(echo_len >= 1472 + 8, "reply carries the payload (%zu)", echo_len);
}

/* ---------------------------------------------------------------------- */
/* UDP through BSD sockets                                                 */

static int udp_sock(void)
{
	struct net_sockaddr_in local = {
		.sin_family = NET_AF_INET,
		.sin_port = net_htons(LOCAL_PORT),
	};
	struct timeval tv = {.tv_sec = 2};
	int s = zsock_socket(NET_AF_INET, NET_SOCK_DGRAM, NET_IPPROTO_UDP);

	zassert_true(s >= 0);
	zassert_ok(zsock_setsockopt(s, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO, &tv, sizeof(tv)));
	zassert_ok(zsock_bind(s, (struct net_sockaddr *)&local, sizeof(local)));
	return s;
}

ZTEST(daynaport_e2e, test_20_udp_echo)
{
	static uint8_t tx[1472], rx[1600];
	struct net_sockaddr_in dst;
	int s = udp_sock();

	peer_addr(&dst, ECHO_PORT);
	for (size_t len = 1; len <= sizeof(tx); len += 97) {
		int n;

		for (size_t i = 0; i < len; i++) {
			tx[i] = (uint8_t)(i * 7 + len);
		}
		n = zsock_sendto(s, tx, len, 0, (struct net_sockaddr *)&dst, sizeof(dst));
		zassert_equal(n, (int)len);
		n = zsock_recv(s, rx, sizeof(rx), 0);
		zassert_equal(n, (int)len, "echo of %zu bytes: got %d", len, n);
		zassert_mem_equal(rx, tx, len);
	}
	zsock_close(s);
}

ZTEST(daynaport_e2e, test_21_udp_burst_multi_packet)
{
	static uint8_t rx[1600];
	char msg[32];
	struct dayna_status s0, s1;
	uint8_t my_ip[4];
	unsigned int key;
	int s = udp_sock();
	bool seen[16] = {0};

	dayna_get_status(eth, &s0);
	memcpy(my_ip, peer.offer_ip, 4);
	/* 16 datagrams land in the device queue at once (queue depth 20) */
	key = irq_lock();
	for (int i = 0; i < 16; i++) {
		snprintk(msg, sizeof(msg), "burst-%02d", i);
		zassert_ok(fake_peer_send_udp(dev_mac, my_ip, ECHO_PORT, LOCAL_PORT, msg,
					      strlen(msg)));
	}
	irq_unlock(key);

	for (int i = 0; i < 16; i++) {
		int n = zsock_recv(s, rx, sizeof(rx), 0);
		int idx;

		zassert_equal(n, 8, "datagram %d: %d", i, n);
		zassert_mem_equal(rx, "burst-", 6);
		idx = (rx[6] - '0') * 10 + (rx[7] - '0');
		zassert_true(idx >= 0 && idx < 16);
		seen[idx] = true;
	}
	for (int i = 0; i < 16; i++) {
		zassert_true(seen[i], "datagram %d missing", i);
	}
	dayna_get_status(eth, &s1);
	if (IS_ENABLED(CONFIG_ETH_DAYNAPORT_MULTI_PACKET)) {
		zassert_true(s1.cnt.multi_reads > s0.cnt.multi_reads);
	}
	zassert_equal(s1.cnt.rx_dropped, s0.cnt.rx_dropped);
	zsock_close(s);
}

ZTEST(daynaport_e2e, test_zz_summary)
{
	struct dayna_status st;
	struct fake_peer_stats *ps = fake_peer_get_stats();

	dayna_get_status(eth, &st);
	TC_PRINT("driver: reads %u empty %u multi %u max/read %u rx %u tx %u drop %u\n",
		 st.cnt.reads, st.cnt.empty_reads, st.cnt.multi_reads, st.cnt.max_per_read,
		 st.cnt.rx_packets, st.cnt.tx_packets, st.cnt.rx_dropped);
	TC_PRINT("peer: arp %u/%u icmp %u udp %u dhcp %u/%u other %u\n", ps->arp_req,
		 ps->arp_rep, ps->icmp_echo, ps->udp_echo, ps->dhcp_discover, ps->dhcp_request,
		 ps->other);
	zassert_true(st.carrier);
}
