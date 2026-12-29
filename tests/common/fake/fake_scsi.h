/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Software model of an NCR 5380 wired like the Macintosh SE/Classic, the
 * SCSI bus, and target devices. The driver under test reaches it through
 * CONFIG_SCSI_NCR5380_IO_HOOKS (ncr5380_io_read8/write8 are defined in
 * fake_ncr5380.c). Time is counted in register accesses ("ticks").
 */

#ifndef FAKE_SCSI_H_
#define FAKE_SCSI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/sys/sys_io.h>

#define FAKE_MAX_DIN  8192
#define FAKE_MAX_GAPS 32

struct fake_target;

struct fake_target_ops {
	/* A full CDB arrived. Call fake_tgt_data_in/_data_out/_status. */
	void (*command)(struct fake_target *t, const uint8_t *cdb, int len);
	/* One DATA OUT byte. Return true while more bytes are wanted. */
	bool (*data_out)(struct fake_target *t, uint8_t b);
	/* RST was asserted on the bus. */
	void (*bus_reset)(struct fake_target *t);
};

struct fake_target {
	const struct fake_target_ops *ops;
	void *ctx;
	uint8_t id;

	/* response, filled by ops->command() */
	uint8_t din[FAKE_MAX_DIN];
	size_t din_len;
	struct {
		size_t pos;
		uint32_t ticks;
	} gaps[FAKE_MAX_GAPS];
	int ngaps;
	bool dout;
	uint8_t status;

	/* fault injection */
	uint32_t sel_delay;      /* ticks until BSY after selection */
	bool ignore_selection;   /* behave as absent (sticky) */
	int drop_bsy_after;      /* >= 0: go bus free after N data bytes (one-shot) */
	bool hang_in_data;       /* never REQ in the data phase (one-shot) */
	bool want_long_cdb;      /* ask for 2 extra CDB bytes (one-shot) */
	uint8_t bad_phase;       /* != 0: enter this phase instead of STATUS (one-shot) */

	/* observation */
	uint32_t selections;
	uint32_t commands;
	uint8_t last_cdb[16];
	int last_cdb_len;
	uint32_t resets_seen;
};

struct fake_bus_stats {
	uint32_t bad_access;     /* access outside the decoded Mac addresses */
	uint32_t conflicts;      /* both sides drove the data bus */
	uint32_t undriven;       /* target latched a byte nobody drove */
	uint32_t dack_errors;    /* DACK access with no transfer possible ("bus error") */
	uint32_t dack_reads, dack_writes;
	uint32_t resets;
	uint32_t arbitrations;
	uint32_t reads, writes;
	uint32_t blind_stalls;   /* DACK accesses that had to wait for REQ */
};

void fake_bus_init(mem_addr_t regs, mem_addr_t dack, uint8_t shift, uint8_t write_offset,
		   uint16_t dack_read_offset, uint16_t dack_write_offset);
void fake_bus_attach(struct fake_target *t, uint8_t id);
void fake_bus_detach(uint8_t id);
struct fake_bus_stats *fake_bus_get_stats(void);
void fake_bus_clear_stats(void);
/* Make the next @p n arbitrations end with LA set. */
void fake_bus_lose_arbitration(int n);
/* Hold BSY asserted by a phantom device (stuck bus) until cleared or RST. */
void fake_bus_stuck_bsy(bool on);
/* true when no transaction is in progress */
bool fake_bus_idle(void);

/* For ops->command() */
void fake_tgt_data_in(struct fake_target *t, const void *buf, size_t len, uint8_t status);
void fake_tgt_data_out(struct fake_target *t, uint8_t status);
void fake_tgt_status(struct fake_target *t, uint8_t status);
void fake_tgt_gap(struct fake_target *t, size_t pos, uint32_t ticks);

/* ---- simple disk target (INQUIRY, TUR, REQUEST SENSE, READ(6)) ---- */
struct fake_disk {
	struct fake_target t;
	uint8_t sense_key;
	bool unit_attention;     /* next non-INQUIRY command gets CHECK CONDITION */
};
void fake_disk_init(struct fake_disk *d, uint8_t id);

/* ---- BlueSCSI v2026.08.17 DaynaPORT target ---- */
#define FAKE_DAYNA_QUEUE  20     /* NETWORK_PACKET_QUEUE_SIZE (network.h:27) */
#define FAKE_DAYNA_PKTMAX 1520   /* NETWORK_PACKET_MAX_SIZE (network.h:30) */

struct fake_wifi_net {
	char ssid[64];
	uint8_t bssid[6];
	int8_t rssi;
	uint8_t channel;
	uint8_t flags;
};

typedef void (*fake_dayna_tx_cb)(const uint8_t *frame, size_t len, void *user);

struct fake_dayna {
	struct fake_target t;
	uint8_t mac[6];
	bool enabled;
	/* scsiNetworkInboundQueue */
	uint8_t packets[FAKE_DAYNA_QUEUE][FAKE_DAYNA_PKTMAX];
	uint16_t sizes[FAKE_DAYNA_QUEUE];
	uint8_t write_index, read_index;
	/* WRITE parser */
	int wstate;
	uint16_t wlen, wpos;
	uint8_t whdr[4];
	uint8_t wbuf[FAKE_DAYNA_PKTMAX];
	bool wsingle;
	uint8_t join_buf[130];
	uint16_t dout_len, dout_pos;
	uint8_t dout_buf[256];
	uint8_t dout_cmd[6];
	/* WiFi */
	struct fake_wifi_net cur;
	struct fake_wifi_net nets[10];
	int nnets;
	bool scan_running;
	int scan_polls_left;
	char joined_ssid[64];
	char joined_key[64];
	uint8_t joined_channel;
	uint32_t joins;
	bool no_wifi_cmds;       /* behave like firmware without 0x1C */
	/* observation */
	uint8_t mcast[8][6];
	int nmcast;
	uint32_t tx_frames;
	uint32_t reads;
	uint8_t last_read_cdb5;
	uint16_t last_read_size;
	uint32_t last_read_npkts;
	uint32_t tx_single, tx_framed;
	fake_dayna_tx_cb tx_cb;
	void *tx_user;
	/* raw copy of the last frame written by the host */
	uint8_t last_tx[FAKE_DAYNA_PKTMAX];
	uint16_t last_tx_len;
};

void fake_dayna_init(struct fake_dayna *d, uint8_t id, const uint8_t mac[6]);
/* scsiNetworkEnqueue (network.c:482-520); returns 1 if queued */
int fake_dayna_enqueue(struct fake_dayna *d, const uint8_t *buf, size_t len);
int fake_dayna_queued(struct fake_dayna *d);
uint32_t fake_crc32(const void *buf, size_t size);

/* ---- network peer behind the DaynaPORT (ARP, ICMP echo, UDP echo, DHCP) ---- */
struct fake_peer_cfg {
	uint8_t mac[6];
	uint8_t ip[4];           /* the peer / gateway / DHCP server */
	uint8_t offer_ip[4];     /* address handed out by DHCP */
	uint8_t netmask[4];
	uint16_t echo_port;      /* UDP echo */
};
struct fake_peer_stats {
	uint32_t arp_req, arp_rep, icmp_echo, udp_echo, dhcp_discover, dhcp_request, other;
};
void fake_peer_init(struct fake_dayna *d, const struct fake_peer_cfg *cfg);
struct fake_peer_stats *fake_peer_get_stats(void);
/* Send a UDP datagram from the peer to (dst_mac, dst_ip:dst_port). */
int fake_peer_send_udp(const uint8_t dst_mac[6], const uint8_t dst_ip[4], uint16_t src_port,
		       uint16_t dst_port, const void *payload, size_t len);

#endif /* FAKE_SCSI_H_ */
