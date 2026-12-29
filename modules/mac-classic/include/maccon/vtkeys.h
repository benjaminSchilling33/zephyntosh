/*
 * Decoder for keyboard byte streams from a VT100/xterm-style terminal
 * (UART console, native_sim stdin) into struct mc_key.
 *
 * Understands ESC [ A..D/H/F, ESC O A..D/H/F/P..S, ESC [ n ~ (Home, Ins,
 * Del, End, PgUp, PgDn, F-keys), xterm modifier parameters (";2" Shift,
 * ";3" Alt -> Cmd, ";5" Ctrl, ...), ESC <char> -> Cmd-<char>, and a lone
 * ESC (reported by vtk_idle() once no further byte arrives). CR LF and
 * CR NUL count as one Return; a lone LF is Return as well.
 */
#ifndef MACCON_VTKEYS_H_
#define MACCON_VTKEYS_H_

#include <stdint.h>
#include <stdbool.h>
#include <maccon/keys.h>

struct vtk {
	uint8_t state;
	uint8_t nparam;
	uint16_t param[2];
	bool last_cr;
};

void vtk_init(struct vtk *v);
/* Feed one byte; returns true and fills *k when a key is complete. */
bool vtk_feed(struct vtk *v, uint8_t b, struct mc_key *k);
/* Call when no byte arrived for a while (e.g. 50 ms): flushes a pending
 * lone ESC. Returns true if a key was produced. */
bool vtk_idle(struct vtk *v, struct mc_key *k);

#endif
