/*
 * Copyright (c) 2026 The mac-zephyr authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Byte-exact encoders/decoders for the BlueSCSI WiFi structures. The device
 * side declares them __attribute__((packed)) (network.h:43-61); we never
 * overlay C structs on wire data so that alignment and endianness of the
 * host CPU (big-endian 68000, little-endian test hosts) do not matter.
 */

#include <string.h>
#include <mac/daynaport.h>

/* wifi_network_entry: ssid[64] bssid[6] int8 rssi u8 channel u8 flags u8 pad */
#define ENT_SSID    0
#define ENT_BSSID   64
#define ENT_RSSI    70
#define ENT_CHANNEL 71
#define ENT_FLAGS   72

BUILD_ASSERT(ENT_FLAGS + 2 == DAYNA_WIFI_ENTRY_LEN);

static size_t bounded_len(const char *s, size_t max)
{
	size_t n = 0;

	while (n < max && s[n] != '\0') {
		n++;
	}
	return n;
}

void dayna_wifi_entry_decode(const uint8_t *raw, struct dayna_wifi_net *out)
{
	size_t n = 0;

	while (n < DAYNA_WIFI_SSID_MAX && raw[ENT_SSID + n] != 0) {
		n++;
	}
	memcpy(out->ssid, &raw[ENT_SSID], n);
	out->ssid[n] = '\0';
	memcpy(out->bssid, &raw[ENT_BSSID], 6);
	out->rssi = (int8_t)raw[ENT_RSSI];
	out->channel = raw[ENT_CHANNEL];
	out->flags = raw[ENT_FLAGS];
}

/* wifi_join_request: ssid[64] key[64] u8 channel u8 pad */
void dayna_wifi_join_encode(uint8_t out[DAYNA_WIFI_JOIN_LEN], const char *ssid, const char *key,
			    uint8_t channel)
{
	size_t n;

	memset(out, 0, DAYNA_WIFI_JOIN_LEN);
	if (ssid != NULL) {
		/* keep a NUL inside the field: the device uses C strings */
		n = bounded_len(ssid, DAYNA_WIFI_SSID_MAX - 1);
		memcpy(&out[0], ssid, n);
	}
	if (key != NULL) {
		n = bounded_len(key, DAYNA_WIFI_KEY_MAX - 1);
		memcpy(&out[64], key, n);
	}
	out[128] = channel;
}
