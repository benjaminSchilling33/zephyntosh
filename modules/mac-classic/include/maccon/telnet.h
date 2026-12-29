/*
 * Telnet-lite: minimal RFC 854 receive filter for the macterm bridge.
 *
 *  - IAC WILL SGA  -> IAC DO SGA      IAC DO SGA   -> IAC WILL SGA
 *  - IAC WILL ECHO -> IAC DO ECHO, server_echo = true (local echo off)
 *  - IAC WILL x    -> IAC DONT x      IAC DO x     -> IAC WONT x
 *  - IAC WONT ECHO -> server_echo = false
 *  - IAC DONT/WONT x, other 2-byte commands (NOP, GA, ...): ignored
 *  - IAC SB ... IAC SE: skipped
 *  - IAC IAC: data byte 0xFF (dropped by the ASCII sanitizer)
 * Every reply is sent at most once per (command, option) pair.
 *
 * Data bytes are sanitized: printable ASCII plus \r \n \b \t \a pass,
 * everything else (other C0 controls, DEL, >= 0x80) is dropped. NUL after
 * CR (telnet "CR NUL") disappears naturally.
 */
#ifndef MACCON_TELNET_H_
#define MACCON_TELNET_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define TN_IAC  255
#define TN_DONT 254
#define TN_DO   253
#define TN_WONT 252
#define TN_WILL 251
#define TN_SB   250
#define TN_GA   249
#define TN_NOP  241
#define TN_SE   240
#define TN_IP   244

#define TN_OPT_ECHO 1
#define TN_OPT_SGA  3

typedef void (*tn_send_fn)(void *ctx, const uint8_t *buf, size_t len);

struct tn {
	uint8_t state;
	uint8_t cmd;
	bool in_sb;
	bool server_echo;
	uint8_t sent[4][32]; /* bitmaps: WILL WONT DO DONT x 256 options */
	tn_send_fn send;
	void *send_ctx;
};

void tn_init(struct tn *t, tn_send_fn send, void *ctx);

/* Filter n received bytes. Clean data is written to out (capacity >= n),
 * replies go through t->send. Returns the number of bytes in out. */
size_t tn_rx(struct tn *t, const uint8_t *in, size_t n, uint8_t *out);

/* Helpers that build outgoing data (all ASCII, so no IAC doubling). */
#define TN_CANCEL_BYTE 0x03

#endif
