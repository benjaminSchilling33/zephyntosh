/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A tiny IPv4 host "behind" the fake DaynaPORT: answers ARP for its own
 * address, ICMP echo, UDP echo, and acts as a DHCPv4 server. Frames written
 * by the driver arrive via the fake_dayna tx callback; replies are queued
 * with fake_dayna_enqueue() exactly like BlueSCSI queues WiFi frames.
 * All multi-byte fields are built with sys_put_be16/32 (endian-neutral).
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include "fake_scsi.h"

#define ETH_HLEN 14
#define IP_HLEN  20
#define UDP_HLEN 8

static struct fake_dayna *peer_dev;
static struct fake_peer_cfg P;
static struct fake_peer_stats S;
static uint16_t ip_id = 1;

struct fake_peer_stats *fake_peer_get_stats(void)
{
	return &S;
}

static uint16_t csum_add(uint32_t sum, const uint8_t *p, size_t len)
{
	while (len > 1) {
		sum += sys_get_be16(p);
		p += 2;
		len -= 2;
	}
	if (len) {
		sum += (uint32_t)p[0] << 8;
	}
	while (sum >> 16) {
		sum = (sum & 0xffff) + (sum >> 16);
	}
	return (uint16_t)sum;
}

static uint16_t csum(const uint8_t *p, size_t len)
{
	return (uint16_t)~csum_add(0, p, len);
}

static size_t build_ip(uint8_t *f, const uint8_t dst_mac[6], const uint8_t dst_ip[4],
		       uint8_t proto, size_t payload_len)
{
	uint8_t *ip = f + ETH_HLEN;

	memcpy(f, dst_mac, 6);
	memcpy(f + 6, P.mac, 6);
	sys_put_be16(0x0800, f + 12);
	memset(ip, 0, IP_HLEN);
	ip[0] = 0x45;
	sys_put_be16(IP_HLEN + payload_len, ip + 2);
	sys_put_be16(ip_id++, ip + 4);
	ip[8] = 64;
	ip[9] = proto;
	memcpy(ip + 12, P.ip, 4);
	memcpy(ip + 16, dst_ip, 4);
	sys_put_be16(csum(ip, IP_HLEN), ip + 10);
	return ETH_HLEN + IP_HLEN + payload_len;
}

static void udp_finish(uint8_t *ip, size_t udp_len)
{
	uint8_t *udp = ip + IP_HLEN;
	uint8_t pseudo[12];
	uint32_t sum;
	uint16_t c;

	memcpy(pseudo, ip + 12, 8);
	pseudo[8] = 0;
	pseudo[9] = 17;
	sys_put_be16(udp_len, pseudo + 10);
	sys_put_be16(0, udp + 6);
	sum = csum_add(0, pseudo, sizeof(pseudo));
	c = (uint16_t)~csum_add(sum, udp, udp_len);
	sys_put_be16(c == 0 ? 0xffff : c, udp + 6);
}

int fake_peer_send_udp(const uint8_t dst_mac[6], const uint8_t dst_ip[4], uint16_t src_port,
		       uint16_t dst_port, const void *payload, size_t len)
{
	static uint8_t f[1514];
	size_t udp_len = UDP_HLEN + len;
	uint8_t *ip = f + ETH_HLEN;
	uint8_t *udp = ip + IP_HLEN;
	size_t flen;

	if (ETH_HLEN + IP_HLEN + udp_len > sizeof(f)) {
		return -EMSGSIZE;
	}
	flen = build_ip(f, dst_mac, dst_ip, 17, udp_len);
	sys_put_be16(src_port, udp);
	sys_put_be16(dst_port, udp + 2);
	sys_put_be16(udp_len, udp + 4);
	memcpy(udp + UDP_HLEN, payload, len);
	udp_finish(ip, udp_len);
	return fake_dayna_enqueue(peer_dev, f, flen) ? 0 : -ENOBUFS;
}

static void handle_arp(const uint8_t *f, size_t len)
{
	static uint8_t r[42];
	const uint8_t *a = f + ETH_HLEN;

	if (len < 42 || sys_get_be16(a) != 1 || sys_get_be16(a + 2) != 0x0800) {
		return;
	}
	if (sys_get_be16(a + 6) != 1) {
		return;
	}
	S.arp_req++;
	if (memcmp(a + 24, P.ip, 4) != 0) {
		return;
	}
	memcpy(r, a + 8, 6); /* to the sender */
	memcpy(r + 6, P.mac, 6);
	sys_put_be16(0x0806, r + 12);
	sys_put_be16(1, r + 14);
	sys_put_be16(0x0800, r + 16);
	r[18] = 6;
	r[19] = 4;
	sys_put_be16(2, r + 20);
	memcpy(r + 22, P.mac, 6);
	memcpy(r + 28, P.ip, 4);
	memcpy(r + 32, a + 8, 6);
	memcpy(r + 38, a + 14, 4);
	if (fake_dayna_enqueue(peer_dev, r, sizeof(r))) {
		S.arp_rep++;
	}
}

static void handle_icmp(const uint8_t *f, size_t len, const uint8_t *ip, size_t ihl,
			size_t ip_len)
{
	static uint8_t r[1514];
	const uint8_t *icmp = ip + ihl;
	size_t icmp_len = ip_len - ihl;
	uint8_t *ri;

	if (icmp_len < 8 || icmp[0] != 8) {
		return;
	}
	S.icmp_echo++;
	build_ip(r, f + 6, ip + 12, 1, icmp_len);
	ri = r + ETH_HLEN + IP_HLEN;
	memcpy(ri, icmp, icmp_len);
	ri[0] = 0;
	sys_put_be16(0, ri + 2);
	sys_put_be16(csum(ri, icmp_len), ri + 2);
	(void)fake_dayna_enqueue(peer_dev, r, ETH_HLEN + IP_HLEN + icmp_len);
}

static const uint8_t bcast_mac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint8_t bcast_ip[4] = {255, 255, 255, 255};

static void handle_dhcp(const uint8_t *bootp, size_t len)
{
	static uint8_t reply[300];
	const uint8_t *opt;
	uint8_t type = 0;
	uint8_t *o;
	size_t n;

	if (len < 240 || bootp[0] != 1 || sys_get_be32(bootp + 236) != 0x63825363) {
		return;
	}
	for (opt = bootp + 240; opt < bootp + len && *opt != 255;) {
		if (*opt == 0) {
			opt++;
			continue;
		}
		if (opt[0] == 53 && opt[1] == 1) {
			type = opt[2];
		}
		opt += 2 + opt[1];
	}
	if (type == 1) {
		S.dhcp_discover++;
	} else if (type == 3) {
		S.dhcp_request++;
	} else {
		return;
	}

	memset(reply, 0, sizeof(reply));
	reply[0] = 2;
	reply[1] = 1;
	reply[2] = 6;
	memcpy(reply + 4, bootp + 4, 4); /* xid */
	memcpy(reply + 10, bootp + 10, 2); /* flags */
	memcpy(reply + 16, P.offer_ip, 4); /* yiaddr */
	memcpy(reply + 20, P.ip, 4); /* siaddr */
	memcpy(reply + 28, bootp + 28, 16); /* chaddr */
	sys_put_be32(0x63825363, reply + 236);
	o = reply + 240;
	*o++ = 53; *o++ = 1; *o++ = (type == 1) ? 2 : 5;
	*o++ = 54; *o++ = 4; memcpy(o, P.ip, 4); o += 4;
	*o++ = 51; *o++ = 4; sys_put_be32(3600, o); o += 4;
	*o++ = 1;  *o++ = 4; memcpy(o, P.netmask, 4); o += 4;
	*o++ = 3;  *o++ = 4; memcpy(o, P.ip, 4); o += 4;
	*o++ = 255;
	n = o - reply;
	(void)fake_peer_send_udp(bcast_mac, bcast_ip, 67, 68, reply, n);
}

static void handle_udp(const uint8_t *f, const uint8_t *ip, size_t ihl, size_t ip_len)
{
	const uint8_t *udp = ip + ihl;
	uint16_t sport, dport, ulen;

	if (ip_len < ihl + UDP_HLEN) {
		return;
	}
	sport = sys_get_be16(udp);
	dport = sys_get_be16(udp + 2);
	ulen = sys_get_be16(udp + 4);
	if (ulen < UDP_HLEN || ulen > ip_len - ihl) {
		return;
	}
	if (dport == 67) {
		handle_dhcp(udp + UDP_HLEN, ulen - UDP_HLEN);
		return;
	}
	if (dport == P.echo_port && memcmp(ip + 16, P.ip, 4) == 0) {
		S.udp_echo++;
		(void)fake_peer_send_udp(f + 6, ip + 12, dport, sport, udp + UDP_HLEN,
					 ulen - UDP_HLEN);
		return;
	}
	S.other++;
}

static void peer_rx(const uint8_t *f, size_t len, void *user)
{
	uint16_t type;
	const uint8_t *ip;
	size_t ihl, ip_len;

	ARG_UNUSED(user);
	if (len < ETH_HLEN) {
		return;
	}
	type = sys_get_be16(f + 12);
	if (type == 0x0806) {
		handle_arp(f, len);
		return;
	}
	if (type != 0x0800 || len < ETH_HLEN + IP_HLEN) {
		S.other++;
		return;
	}
	ip = f + ETH_HLEN;
	ihl = (ip[0] & 0x0f) * 4;
	ip_len = sys_get_be16(ip + 2);
	if (ip_len > len - ETH_HLEN || ihl < IP_HLEN) {
		return;
	}
	if (ip[9] == 1 && memcmp(ip + 16, P.ip, 4) == 0) {
		handle_icmp(f, len, ip, ihl, ip_len);
	} else if (ip[9] == 17) {
		handle_udp(f, ip, ihl, ip_len);
	} else {
		S.other++;
	}
}

void fake_peer_init(struct fake_dayna *d, const struct fake_peer_cfg *cfg)
{
	peer_dev = d;
	P = *cfg;
	memset(&S, 0, sizeof(S));
	d->tx_cb = peer_rx;
	d->tx_user = NULL;
}
