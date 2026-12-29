/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * DaynaPORT driver against the BlueSCSI v2026.08.17 target model:
 * probe, READ framing (single/multi packet, padding, CRC), WRITE framing,
 * multicast, WiFi vendor commands, carrier, reset recovery.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/irq.h>
#include <zephyr/ztest.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>
#include <mac/scsi.h>
#include <mac/daynaport.h>
#include "fake_scsi.h"

#define SCSI_NODE  DT_NODELABEL(scsi)
#define DAYNA_NODE DT_NODELABEL(dayna)
#define DAYNA_ID   4
#define ETHERTYPE_TEST 0x88b5

static const struct device *const host = DEVICE_DT_GET(SCSI_NODE);
static const struct device *const eth = DEVICE_DT_GET(DAYNA_NODE);
static struct fake_dayna fd;
static const uint8_t dev_mac[6] = {0x00, 0x80, 0x19, 0x12, 0x34, 0x56};
static struct net_if *iface;
static int psock = -1;

static int fake_setup(void)
{
	fake_bus_init(DT_REG_ADDR_BY_IDX(SCSI_NODE, 0), DT_REG_ADDR_BY_IDX(SCSI_NODE, 1), 4, 1,
		      0x60, 0x01);
	fake_dayna_init(&fd, DAYNA_ID, dev_mac);
	strcpy(fd.cur.ssid, "TestNet");
	fd.cur.rssi = -61;
	fd.cur.channel = 11;
	return 0;
}
SYS_INIT(fake_setup, PRE_KERNEL_1, 0);

/* ---------------------------------------------------------------------- */

static void build_frame(uint8_t *f, size_t len, uint8_t seed)
{
	memcpy(f, dev_mac, 6);
	f[6] = 0x02; f[7] = 0x00; f[8] = 0x00; f[9] = 0x00; f[10] = 0x00; f[11] = seed;
	sys_put_be16(ETHERTYPE_TEST, f + 12);
	for (size_t i = 14; i < len; i++) {
		f[i] = (uint8_t)(seed + i);
	}
}

static int recv_frame(uint8_t *buf, size_t size)
{
	return zsock_recv(psock, buf, size, 0);
}

static void drain_socket(void)
{
	static uint8_t tmp[1600];

	while (zsock_recv(psock, tmp, sizeof(tmp), ZSOCK_MSG_DONTWAIT) > 0) {
	}
}

static bool wait_for(bool (*cond)(void), int ms)
{
	for (int i = 0; i < ms / 10; i++) {
		if (cond()) {
			return true;
		}
		k_msleep(10);
	}
	return cond();
}

static struct dayna_status st(void)
{
	struct dayna_status s;

	dayna_get_status(eth, &s);
	return s;
}

static void *suite_setup(void)
{
	struct net_sockaddr_ll addr = {0};
	struct timeval tv = {.tv_sec = 2};

	zassert_true(device_is_ready(eth));
	iface = net_if_lookup_by_dev(eth);
	zassert_not_null(iface);

	psock = zsock_socket(NET_AF_PACKET, NET_SOCK_RAW, net_htons(ETH_P_ALL));
	zassert_true(psock >= 0, "packet socket %d", errno);
	zassert_ok(zsock_setsockopt(psock, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO, &tv, sizeof(tv)));
	addr.sll_family = NET_AF_PACKET;
	addr.sll_protocol = net_htons(ETH_P_ALL);
	addr.sll_ifindex = net_if_get_by_iface(iface);
	zassert_ok(zsock_bind(psock, (struct net_sockaddr *)&addr, sizeof(addr)));
	return NULL;
}

static void before_each(void *f)
{
	ARG_UNUSED(f);
	drain_socket();
	fake_bus_clear_stats();
}

static void after_each(void *f)
{
	struct fake_bus_stats *s = fake_bus_get_stats();

	ARG_UNUSED(f);
	zassert_equal(s->bad_access, 0);
	zassert_equal(s->conflicts, 0);
	zassert_equal(s->undriven, 0);
	zassert_equal(s->dack_errors, 0);
}

ZTEST_SUITE(daynaport, NULL, suite_setup, before_each, after_each, NULL);

/* ---------------------------------------------------------------------- */

ZTEST(daynaport, test_00_probe)
{
	struct dayna_status s = st();
	struct net_linkaddr *ll = net_if_get_link_addr(iface);

	zassert_true(s.present);
	zassert_true(s.enabled);
	zassert_equal(s.scsi_id, DAYNA_ID);
	zassert_mem_equal(s.mac, dev_mac, 6);
	zassert_str_equal(s.revision, "2.0f");
	zassert_true(fd.enabled, "0x0E enable reached the device");
	zassert_equal(ll->len, 6);
	zassert_mem_equal(ll->addr, dev_mac, 6);
}

static bool carrier_on(void)
{
	return net_if_is_carrier_ok(iface);
}

static bool carrier_off(void)
{
	return !net_if_is_carrier_ok(iface);
}

ZTEST(daynaport, test_01_carrier_on)
{
	zassert_true(wait_for(carrier_on, 2000));
	zassert_true(st().wifi_supported);
}

ZTEST(daynaport, test_rx_one_frame)
{
	uint8_t f[100], r[1600];
	int n;

	build_frame(f, sizeof(f), 1);
	zassert_equal(fake_dayna_enqueue(&fd, f, sizeof(f)), 1);
	n = recv_frame(r, sizeof(r));
	zassert_equal(n, 100, "got %d (CRC must be stripped)", n);
	zassert_mem_equal(r, f, 100);
	zassert_equal(fd.last_read_cdb5,
		      IS_ENABLED(CONFIG_ETH_DAYNAPORT_MULTI_PACKET) ? 0xc0 : 0x80);
	zassert_equal(fd.last_read_size, CONFIG_ETH_DAYNAPORT_READ_ALLOC);
}

ZTEST(daynaport, test_rx_short_frame_padded)
{
	uint8_t f[20], r[1600];
	int n;

	build_frame(f, sizeof(f), 2);
	zassert_equal(fake_dayna_enqueue(&fd, f, sizeof(f)), 1);
	n = recv_frame(r, sizeof(r));
	zassert_equal(n, 60, "BlueSCSI pads to 60 before the CRC");
	zassert_mem_equal(r, f, 20);
	for (int i = 20; i < 60; i++) {
		zassert_equal(r[i], 0);
	}
}

ZTEST(daynaport, test_rx_multi_packet_read)
{
	static uint8_t f[8][200];
	uint8_t r[1600];
	struct dayna_status s0 = st();
	unsigned int key;

	/* queue atomically so one READ sees all of them */
	key = irq_lock();
	for (int i = 0; i < 8; i++) {
		build_frame(f[i], 64 + 16 * i, 0x40 + i);
		fake_dayna_enqueue(&fd, f[i], 64 + 16 * i);
	}
	irq_unlock(key);

	for (int i = 0; i < 8; i++) {
		int n = recv_frame(r, sizeof(r));

		zassert_equal(n, 64 + 16 * i, "frame %d len %d", i, n);
		zassert_mem_equal(r, f[i], n, "frame %d", i);
	}
	if (IS_ENABLED(CONFIG_ETH_DAYNAPORT_MULTI_PACKET)) {
		zassert_true(st().cnt.multi_reads > s0.cnt.multi_reads, "several packets per READ");
		zassert_true(st().cnt.max_per_read > 1);
	} else {
		zassert_equal(st().cnt.multi_reads, s0.cnt.multi_reads, "one packet per READ");
	}
}

ZTEST(daynaport, test_rx_many_small_one_read)
{
	/*
	 * 19 minimum-size frames (the 20-slot ring holds 19, network.h:27,
	 * network.c:509-517). In multi-packet mode BlueSCSI sends them all in
	 * one READ (70 bytes each on the wire, far below the 1530-byte
	 * continuation limit); none may be dropped for lack of queue slots.
	 */
	static uint8_t f[19][60];
	uint8_t r[1600];
	struct dayna_status s0 = st();
	unsigned int key = irq_lock();

	for (int i = 0; i < 19; i++) {
		build_frame(f[i], sizeof(f[i]), 0x20 + i);
		zassert_equal(fake_dayna_enqueue(&fd, f[i], sizeof(f[i])), 1);
	}
	irq_unlock(key);
	for (int i = 0; i < 19; i++) {
		int n = recv_frame(r, sizeof(r));

		zassert_equal(n, 60, "frame %d len %d", i, n);
		zassert_mem_equal(r, f[i], 60, "frame %d", i);
	}
	zassert_equal(st().cnt.rx_dropped, s0.cnt.rx_dropped);
	if (IS_ENABLED(CONFIG_ETH_DAYNAPORT_MULTI_PACKET)) {
		zassert_equal(st().cnt.max_per_read, 19, "max/read %u", st().cnt.max_per_read);
	}
}

ZTEST(daynaport, test_rx_full_size_frames)
{
	static uint8_t f[3][1514];
	static uint8_t r[1600];
	unsigned int key = irq_lock();

	for (int i = 0; i < 3; i++) {
		build_frame(f[i], sizeof(f[i]), 0x80 + i);
		fake_dayna_enqueue(&fd, f[i], sizeof(f[i]));
	}
	irq_unlock(key);
	for (int i = 0; i < 3; i++) {
		int n = recv_frame(r, sizeof(r));

		zassert_equal(n, 1514, "frame %d len %d", i, n);
		zassert_mem_equal(r, f[i], 1514);
	}
	/* firmware cap: at most ~2 full-size packets per READ (network.c:294-298) */
	zassert_true(fd.last_read_npkts <= 2);
}

ZTEST(daynaport, test_rx_crc_error_dropped)
{
	uint8_t f[80], r[1600];
	struct dayna_status s0 = st();
	unsigned int key;
	int n;

	key = irq_lock();
	build_frame(f, sizeof(f), 3);
	fake_dayna_enqueue(&fd, f, sizeof(f));
	/* corrupt the payload behind the CRC's back */
	fd.packets[(fd.write_index + FAKE_DAYNA_QUEUE - 1) % FAKE_DAYNA_QUEUE][30] ^= 0xff;
	build_frame(f, sizeof(f), 4);
	fake_dayna_enqueue(&fd, f, sizeof(f));
	irq_unlock(key);

	n = recv_frame(r, sizeof(r));
	zassert_equal(n, 80);
	zassert_equal(r[11], 4, "the corrupted frame was dropped");
	zassert_equal(st().cnt.rx_crc_errors, s0.cnt.rx_crc_errors + 1);
}

ZTEST(daynaport, test_rx_bad_length_recovers)
{
	uint8_t f[80], r[1600];
	struct dayna_status s0 = st();
	unsigned int key;
	int n;

	key = irq_lock();
	build_frame(f, sizeof(f), 5);
	fake_dayna_enqueue(&fd, f, sizeof(f));
	/* a length below any valid frame: the driver must drain and go on */
	fd.sizes[(fd.write_index + FAKE_DAYNA_QUEUE - 1) % FAKE_DAYNA_QUEUE] = 10;
	irq_unlock(key);
	k_msleep(200);
	zassert_true(st().cnt.rx_frame_errors > s0.cnt.rx_frame_errors);

	build_frame(f, sizeof(f), 6);
	fake_dayna_enqueue(&fd, f, sizeof(f));
	n = recv_frame(r, sizeof(r));
	zassert_equal(n, 80);
	zassert_equal(r[11], 6);
}

static int send_frame(const uint8_t *f, size_t len, size_t split)
{
	const struct ethernet_api *api = eth->api;
	struct net_pkt *pkt = net_pkt_alloc_on_iface(iface, K_SECONDS(1));
	struct net_buf *a, *b;
	int ret;

	zassert_not_null(pkt);
	a = net_pkt_get_frag(pkt, CONFIG_NET_BUF_DATA_SIZE, K_SECONDS(1));
	zassert_not_null(a);
	net_buf_add_mem(a, f, split);
	net_pkt_frag_add(pkt, a);
	if (len > split) {
		b = net_pkt_get_frag(pkt, CONFIG_NET_BUF_DATA_SIZE, K_SECONDS(1));
		zassert_not_null(b);
		net_buf_add_mem(b, f + split, len - split);
		net_pkt_frag_add(pkt, b);
	}
	ret = api->send(eth, pkt);
	net_pkt_unref(pkt);
	return ret;
}

ZTEST(daynaport, test_tx_short_frame_two_fragments)
{
	uint8_t f[42];
	uint32_t framed = fd.tx_framed;

	build_frame(f, sizeof(f), 7);
	zassert_ok(send_frame(f, sizeof(f), 14));
	zassert_equal(fd.tx_framed, framed + 1, "framed WRITE (cdb[5] != 0)");
	zassert_equal(fd.t.last_cdb[0], 0x0a);
	zassert_equal(fd.t.last_cdb[5], 0x80);
	zassert_equal(sys_get_be16(&fd.t.last_cdb[3]), 60);
	zassert_equal(fd.last_tx_len, 60, "padded to 60");
	zassert_mem_equal(fd.last_tx, f, sizeof(f));
	for (int i = 42; i < 60; i++) {
		zassert_equal(fd.last_tx[i], 0);
	}
}

ZTEST(daynaport, test_tx_full_size)
{
	static uint8_t f[1514];

	build_frame(f, sizeof(f), 8);
	zassert_ok(send_frame(f, sizeof(f), 1000));
	zassert_equal(fd.last_tx_len, 1514);
	zassert_mem_equal(fd.last_tx, f, sizeof(f));
}

ZTEST(daynaport, test_tx_too_big)
{
	static uint8_t f[1600];

	build_frame(f, sizeof(f), 9);
	zassert_equal(send_frame(f, sizeof(f), 1500), -EMSGSIZE);
}

ZTEST(daynaport, test_multicast)
{
	const uint8_t m[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb};
	int n = fd.nmcast;

	zassert_ok(dayna_add_multicast(eth, m));
	zassert_equal(fd.nmcast, n + 1);
	zassert_mem_equal(fd.mcast[n], m, 6);
}

ZTEST(daynaport, test_read_mac)
{
	uint8_t m[6];

	zassert_ok(dayna_read_mac(eth, m));
	zassert_mem_equal(m, dev_mac, 6);
}

ZTEST(daynaport, test_wifi_info)
{
	struct dayna_wifi_net n;

	fd.cur.bssid[0] = 0xde;
	fd.cur.bssid[5] = 0xad;
	fd.cur.flags = 1;
	zassert_ok(dayna_wifi_info(eth, &n));
	zassert_str_equal(n.ssid, "TestNet");
	zassert_equal(n.rssi, -61);
	zassert_equal(n.channel, 11);
	zassert_equal(n.flags, DAYNA_WIFI_FLAG_AUTH);
	zassert_equal(n.bssid[0], 0xde);
	zassert_equal(n.bssid[5], 0xad);
	fd.cur.flags = 0;
}

ZTEST(daynaport, test_wifi_scan)
{
	struct dayna_wifi_net nets[DAYNA_WIFI_MAX_NETS];
	int n;

	fd.nnets = 3;
	strcpy(fd.nets[0].ssid, "Alpha");
	fd.nets[0].rssi = -40;
	fd.nets[0].channel = 1;
	fd.nets[0].flags = 1;
	strcpy(fd.nets[1].ssid, "Bravo-with-a-rather-long-name-of-thirty-two");
	fd.nets[1].rssi = -70;
	fd.nets[1].channel = 6;
	memset(fd.nets[2].ssid, 'Z', 63);
	fd.nets[2].rssi = -90;
	fd.nets[2].channel = 13;

	zassert_ok(dayna_wifi_scan_start(eth));
	zassert_equal(dayna_wifi_scan_results(eth, nets, ARRAY_SIZE(nets)), -EAGAIN,
		      "results before completion -> CHECK CONDITION");
	n = dayna_wifi_scan(eth, nets, ARRAY_SIZE(nets), K_SECONDS(5));
	zassert_equal(n, 3);
	zassert_str_equal(nets[0].ssid, "Alpha");
	zassert_equal(nets[0].rssi, -40);
	zassert_equal(nets[0].flags, 1);
	zassert_str_equal(nets[1].ssid, "Bravo-with-a-rather-long-name-of-thirty-two");
	zassert_equal(nets[1].channel, 6);
	zassert_equal(strlen(nets[2].ssid), 63);
	zassert_equal(nets[2].rssi, -90);

	/* caller buffer smaller than the list */
	zassert_equal(dayna_wifi_scan_results(eth, nets, 2), 2);
}

ZTEST(daynaport, test_wifi_join)
{
	uint32_t joins = fd.joins;
	struct dayna_wifi_net n;

	zassert_ok(dayna_wifi_join(eth, "HomeNet", "s3cret pass", 6));
	zassert_equal(fd.joins, joins + 1);
	zassert_equal(fd.t.last_cdb[0], 0x1c);
	zassert_equal(fd.t.last_cdb[1], 0x05);
	zassert_equal(sys_get_be16(&fd.t.last_cdb[3]), 130, "size must be 130");
	zassert_str_equal(fd.joined_ssid, "HomeNet");
	zassert_str_equal(fd.joined_key, "s3cret pass");
	zassert_equal(fd.joined_channel, 6);
	zassert_ok(dayna_wifi_info(eth, &n));
	zassert_str_equal(n.ssid, "HomeNet");
	zassert_equal(dayna_wifi_join(eth, "", "x", 0), -EINVAL);
	/* restore */
	strcpy(fd.cur.ssid, "TestNet");
	fd.cur.rssi = -61;
	fd.cur.channel = 11;
}

ZTEST(daynaport, test_carrier_follows_wifi)
{
	zassert_true(wait_for(carrier_on, 2000));
	fd.cur.ssid[0] = '\0';
	zassert_true(wait_for(carrier_off, 2000), "SSID empty -> carrier off");
	strcpy(fd.cur.ssid, "TestNet");
	zassert_true(wait_for(carrier_on, 2000));
}

static bool dev_enabled(void)
{
	return fd.enabled;
}

ZTEST(daynaport, test_reenable_after_bus_reset)
{
	uint8_t f[70], r[1600];
	uint32_t re = st().cnt.reenables;
	int n;

	zassert_ok(scsi_bus_reset(host));
	zassert_false(fd.enabled, "model disables on reset");
	zassert_true(wait_for(dev_enabled, 2000), "driver re-enabled the device");
	zassert_true(st().cnt.reenables > re);

	build_frame(f, sizeof(f), 10);
	zassert_equal(fake_dayna_enqueue(&fd, f, sizeof(f)), 1);
	n = recv_frame(r, sizeof(r));
	zassert_equal(n, 70);
}

ZTEST(daynaport, test_wifi_cmds_unsupported)
{
	struct dayna_wifi_net n;

	fd.no_wifi_cmds = true;
	zassert_equal(dayna_wifi_info(eth, &n), -EIO);
	fd.no_wifi_cmds = false;
}

ZTEST(daynaport, test_proto_helpers)
{
	uint8_t raw[DAYNA_WIFI_ENTRY_LEN] = {0};
	uint8_t join[DAYNA_WIFI_JOIN_LEN];
	struct dayna_wifi_net n;
	uint8_t hdr[6] = {0x05, 0xea, 0, 0, 0, 0x10};
	char longkey[100];

	memcpy(raw, "Net", 3);
	raw[64] = 0x11;
	raw[69] = 0x66;
	raw[70] = 0xc4; /* -60 */
	raw[71] = 3;
	raw[72] = 1;
	dayna_wifi_entry_decode(raw, &n);
	zassert_str_equal(n.ssid, "Net");
	zassert_equal(n.bssid[0], 0x11);
	zassert_equal(n.bssid[5], 0x66);
	zassert_equal(n.rssi, -60);
	zassert_equal(n.channel, 3);
	zassert_equal(n.flags, 1);
	zassert_equal(dayna_rx_hdr_len(hdr), 1514);

	memset(longkey, 'k', sizeof(longkey) - 1);
	longkey[sizeof(longkey) - 1] = 0;
	dayna_wifi_join_encode(join, "ssid", longkey, 9);
	zassert_mem_equal(join, "ssid\0", 5);
	zassert_equal(join[64], 'k');
	zassert_equal(join[126], 'k');
	zassert_equal(join[127], 0, "key stays NUL-terminated");
	zassert_equal(join[128], 9);
	zassert_equal(join[129], 0);
}

ZTEST(daynaport, test_zz_stats)
{
	struct dayna_status s = st();

	zassert_true(s.cnt.rx_packets > 10);
	zassert_true(s.cnt.tx_packets >= 2);
	zassert_true(s.cnt.reads > s.cnt.rx_packets / 8);
	TC_PRINT("reads %u empty %u multi %u max/read %u rx %u tx %u crc %u frame %u drop %u\n",
		 s.cnt.reads, s.cnt.empty_reads, s.cnt.multi_reads, s.cnt.max_per_read,
		 s.cnt.rx_packets, s.cnt.tx_packets, s.cnt.rx_crc_errors, s.cnt.rx_frame_errors,
		 s.cnt.rx_dropped);
}
