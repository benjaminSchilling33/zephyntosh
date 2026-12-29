/*
 * mactext glyph renderer, see mactext_render.h.
 *
 * The 6-pixel cells repeat their bit alignment every 8 cells (48 pixels =
 * 3 words). For each of these 8 positions k there is a table of every glyph
 * (normal and inverse) for each scan line, pre-shifted to its place in the
 * word being assembled; glyphs that straddle a word boundary have 32-bit
 * entries (low half: end of the current word, high half: start of the next
 * one). Drawing 8 cells on one scan line is then 8 table ORs and 3 word
 * stores, with no shifting or read-modify-write of the frame buffer.
 * Because of the 1-pixel left margin, the last pixel of position 7 is the
 * first pixel of the next group: it is carried in `tmp`.
 *
 * Words are assembled in a small buffer and copied to the screen, with the
 * first and last word masked so that pixels outside the span (graphics
 * such as the boot logo, neighbouring cells) stay as they are. Short spans
 * (single cells from games and status lines) skip the buffer: each cell's
 * entry is masked straight into its one or two frame buffer words.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include "mactext_render.h"

#define NGLYPH  192 /* 96 normal + 96 inverse */
#define NGROUP  ((MT_COLS + 7) / 8)
#define TMP_W   (3 * NGROUP + 1)

BUILD_ASSERT(MT_CELL_W == 6 && MT_ORIGIN_X == 1, "renderer assumes 6-px cells at x = 1");
BUILD_ASSERT(MT_ORIGIN_X + MT_COLS * MT_CELL_W <= MTR_STRIDE * 8, "grid wider than a line");

/* Byte offset of position k's table inside one scan line's block; width. */
#define K_W(k)    (((k) == 2 || (k) == 5 || (k) == 7) ? 4 : 2)
#define K_OFF0 0
#define K_OFF1 (K_OFF0 + NGLYPH * 2)
#define K_OFF2 (K_OFF1 + NGLYPH * 2)
#define K_OFF3 (K_OFF2 + NGLYPH * 4)
#define K_OFF4 (K_OFF3 + NGLYPH * 2)
#define K_OFF5 (K_OFF4 + NGLYPH * 2)
#define K_OFF6 (K_OFF5 + NGLYPH * 4)
#define K_OFF7 (K_OFF6 + NGLYPH * 2)
#define BLOCK  (K_OFF7 + NGLYPH * 4)

static const uint16_t k_off[8] = {K_OFF0, K_OFF1, K_OFF2, K_OFF3,
				  K_OFF4, K_OFF5, K_OFF6, K_OFF7};
/* word of the group that position k is assembled into */
static const uint8_t k_word[8] = {0, 0, 0, 1, 1, 1, 2, 2};

static uint8_t tbl[MT_CELL_H * BLOCK] __aligned(4);
static uint16_t tmp[MT_CELL_H][TMP_W];
/*
 * (inverse << 8 | character) -> byte offset of the glyph in a table with
 * 16-bit (lut2) or 32-bit (lut4) entries; '?' for codes without a glyph.
 */
static uint16_t lut2[512], lut4[512];
/* pixels of the cell at position k in its first and second word */
static uint16_t m_lo[8], m_hi[8];

/* spans up to this many cells are drawn cell by cell, see cell_direct() */
#define DIRECT_MAX 4

void mtr_init(const uint8_t font[96][10])
{
	for (int v = 0; v < 512; v++) {
		int c = v & 0xFF;
		int g = ((c >= 0x20 && c <= 0x7F) ? c - 0x20 : '?' - 0x20) + ((v & 0x100) ? 96 : 0);

		lut2[v] = (uint16_t)(2 * g);
		lut4[v] = (uint16_t)(4 * g);
	}
	/*
	 * An entry only depends on the position and the 6 pixels of the glyph
	 * row: shift the 64 patterns once per position, then fill the tables
	 * by lookup (this runs at boot, before the first printk).
	 */
	static uint32_t pat[8][64];

	for (int k = 0; k < 8; k++) {
		int rel = 1 + 6 * k - 16 * k_word[k];

		for (int b = 0; b < 64; b++) {
			/* glyph pixel 0 at position rel of a 32-pixel window */
			uint32_t v = ((uint32_t)b << 26) >> rel;

			/* window word 0 -> low half, word 1 -> high half */
			pat[k][b] = (v >> 16) | (v << 16);
		}
		m_lo[k] = (uint16_t)pat[k][63];
		m_hi[k] = (uint16_t)(pat[k][63] >> 16);
	}
	for (int r = 0; r < MT_CELL_H; r++) {
		uint8_t *blk = &tbl[r * BLOCK];

		for (int g = 0; g < NGLYPH; g++) {
			uint8_t bits = font[g % 96][r];

			if (g >= 96) {
				bits ^= 0xFC;
			}
			bits >>= 2;
			for (int k = 0; k < 8; k++) {
				if (K_W(k) == 2) {
					*(uint16_t *)&blk[k_off[k] + 2 * g] = (uint16_t)pat[k][bits];
				} else {
					*(uint32_t *)&blk[k_off[k] + 4 * g] = pat[k][bits];
				}
			}
		}
	}
}

static void group_lines(const uint32_t i[8], uint16_t *t)
{
#if defined(__m68k__)
	const uint8_t *b = tbl;

	/* the 10 scan lines unrolled (no loop counter) */
#define LINE \
	"moveq #0,%%d0\n\t" \
	"move.w (%[t]),%%d0\n\t" \
	"or.w 0(%[b],%%d1.l),%%d0\n\t" \
	"or.w 0(%[b],%%d2.l),%%d0\n\t" \
	"or.l 0(%[b],%%d3.l),%%d0\n\t" \
	"move.w %%d0,(%[t])+\n\t" \
	"clr.w %%d0\n\t" \
	"swap %%d0\n\t" \
	"or.w 0(%[b],%%d4.l),%%d0\n\t" \
	"or.w 0(%[b],%%d5.l),%%d0\n\t" \
	"or.l 0(%[b],%%d6.l),%%d0\n\t" \
	"move.w %%d0,(%[t])+\n\t" \
	"clr.w %%d0\n\t" \
	"swap %%d0\n\t" \
	"or.w 0(%[b],%%d7.l),%%d0\n\t" \
	"or.l 0(%[b],%%a2.l),%%d0\n\t" \
	"move.w %%d0,(%[t])+\n\t" \
	"swap %%d0\n\t" \
	"move.w %%d0,(%[t])\n\t" \
	"lea %c[tstep](%[t]),%[t]\n\t" \
	"lea %c[block](%[b]),%[b]\n\t" \

	__asm__ volatile(
		"movem.l (%[ip]),%%d1-%%d7/%%a2\n\t"
		LINE LINE LINE LINE LINE LINE LINE LINE LINE LINE
		: [b] "+a"(b), [t] "+a"(t)
		: [ip] "a"(i), [block] "i"(BLOCK), [tstep] "i"(2 * TMP_W - 6)
		: "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "a2", "cc", "memory");
#undef LINE
#else
	const uint8_t *b = tbl;

	for (int r = 0; r < MT_CELL_H; r++, b += BLOCK, t += TMP_W) {
		uint32_t a = t[0];

		a |= *(const uint16_t *)(b + i[0]);
		a |= *(const uint16_t *)(b + i[1]);
		a |= *(const uint32_t *)(b + i[2]);
		t[0] = (uint16_t)a;
		a >>= 16;
		a |= *(const uint16_t *)(b + i[3]);
		a |= *(const uint16_t *)(b + i[4]);
		a |= *(const uint32_t *)(b + i[5]);
		t[1] = (uint16_t)a;
		a >>= 16;
		a |= *(const uint16_t *)(b + i[6]);
		a |= *(const uint32_t *)(b + i[7]);
		t[2] = (uint16_t)a;
		t[3] = (uint16_t)(a >> 16);
	}
#endif
}

/*
 * One cell straight into the frame buffer: its table entry masked into one
 * or two words per scan line. Cheaper than assembling a whole group for the
 * single cells that games and status lines draw.
 */
static void cell_direct(uint8_t *top, unsigned int v, int col)
{
	int k = col & 7;
	uint16_t *f = (uint16_t *)top + 3 * (col >> 3) + k_word[k];
	const uint8_t *b = tbl + k_off[k];
	uint16_t keep = (uint16_t)~m_lo[k];

	if (K_W(k) == 2) {
		b += lut2[v];
		for (int r = 0; r < MT_CELL_H; r++) {
			*f = (uint16_t)((*f & keep) | *(const uint16_t *)b);
			f += MTR_STRIDE / 2;
			b += BLOCK;
		}
	} else {
		uint16_t keep1 = (uint16_t)~m_hi[k];

		b += lut4[v];
		for (int r = 0; r < MT_CELL_H; r++) {
			uint32_t e = *(const uint32_t *)b;

			f[0] = (uint16_t)((f[0] & keep) | (uint16_t)e);
			f[1] = (uint16_t)((f[1] & keep1) | (uint16_t)(e >> 16));
			f += MTR_STRIDE / 2;
			b += BLOCK;
		}
	}
}

void mtr_span(uint8_t *top, const char *chars, const uint8_t *attrs, int c0, int c1, int invcol)
{
	if (c1 - c0 <= DIRECT_MAX) {
		for (int c = c0; c < c1; c++) {
			unsigned int v = ((((unsigned int)attrs[c] ^ (c == invcol)) & 1U) << 8) |
					 (unsigned char)chars[c];

			cell_direct(top, v, c);
		}
		return;
	}

	int g0 = c0 >> 3, g1 = (c1 - 1) >> 3;
	int x0 = MT_ORIGIN_X + MT_CELL_W * c0, x1 = MT_ORIGIN_X + MT_CELL_W * c1 - 1;
	int fw0 = x0 >> 4, fw1 = x1 >> 4, j0 = fw0 - 3 * g0;
	uint16_t m0 = (uint16_t)(0xFFFFU >> (x0 & 15));
	uint16_t m1 = (uint16_t)(0xFFFFU << (15 - (x1 & 15)));
	uint32_t i[8];

	for (int r = 0; r < MT_CELL_H; r++) {
		tmp[r][0] = 0; /* nothing carried into the first group */
	}
	for (int g = g0; g <= g1; g++) {
		int col = 8 * g;
		const unsigned char *cp = (const unsigned char *)chars + col;
		const uint8_t *ap = attrs + col;

		if (col + 8 <= MT_COLS) {
#define IX(k, lut) (K_OFF##k + lut[((ap[k] & 1U) << 8) | cp[k]])
			i[0] = IX(0, lut2);
			i[1] = IX(1, lut2);
			i[2] = IX(2, lut4);
			i[3] = IX(3, lut2);
			i[4] = IX(4, lut2);
			i[5] = IX(5, lut4);
			i[6] = IX(6, lut2);
			i[7] = IX(7, lut4);
#undef IX
		} else {
			/* last, partial group: cells past the grid are blank */
			for (int k = 0; k < 8; k++) {
				unsigned int v = col + k < MT_COLS ? ((ap[k] & 1U) << 8) | cp[k] : ' ';

				i[k] = k_off[k] + (K_W(k) == 4 ? lut4[v] : lut2[v]);
			}
		}
		if (invcol >= col && invcol < col + 8) {
			int k = invcol - col;
			unsigned int v = (((ap[k] & 1U) ^ 1U) << 8) | cp[k];

			i[k] = k_off[k] + (K_W(k) == 4 ? lut4[v] : lut2[v]);
		}
		group_lines(i, &tmp[0][3 * (g - g0)]);
	}

	if (fw0 == fw1) {
		m0 &= m1;
	}
	for (int r = 0; r < MT_CELL_H; r++) {
		uint16_t *f = (uint16_t *)(top + r * MTR_STRIDE) + fw0;
		const uint16_t *s = &tmp[r][j0];
		int n = fw1 - fw0;

		*f = (uint16_t)((*f & ~m0) | (*s & m0));
		if (n == 0) {
			continue;
		}
		f++;
		s++;
		/* inner words, two at a time (the 68000 allows longs at even addresses) */
		for (n--; n >= 2; n -= 2) {
			*(uint32_t *)f = *(const uint32_t *)s;
			f += 2;
			s += 2;
		}
		if (n > 0) {
			*f++ = *s++;
		}
		*f = (uint16_t)((*f & ~m1) | (*s & m1));
	}
}

/*
 * Forward byte move (dst below src, may overlap) for the shadow buffers;
 * picolibc's memmove is a byte loop. Longs when both have the same
 * alignment (68000: even addresses), else an unrolled byte loop.
 */
void mtr_move(void *dst, const void *src, size_t n)
{
	uint8_t *d = dst;
	const uint8_t *s = src;

	if ((((uintptr_t)d ^ (uintptr_t)s) & 1U) == 0U) {
		if (((uintptr_t)d & 1U) != 0U && n > 0U) {
			*d++ = *s++;
			n--;
		}
		uint32_t *dl = (uint32_t *)d;
		const uint32_t *sl = (const uint32_t *)s;

		for (; n >= 16U; n -= 16U) {
			dl[0] = sl[0];
			dl[1] = sl[1];
			dl[2] = sl[2];
			dl[3] = sl[3];
			dl += 4;
			sl += 4;
		}
		d = (uint8_t *)dl;
		s = (const uint8_t *)sl;
	} else {
		for (; n >= 4U; n -= 4U) {
			d[0] = s[0];
			d[1] = s[1];
			d[2] = s[2];
			d[3] = s[3];
			d += 4;
			s += 4;
		}
	}
	while (n-- > 0U) {
		*d++ = *s++;
	}
}

void mtr_fill(void *dst, uint8_t v, size_t n)
{
	uint8_t *d = dst;

	if (((uintptr_t)d & 1U) != 0U && n > 0U) {
		*d++ = v;
		n--;
	}
	uint32_t w = v * 0x01010101U;
	uint32_t *dl = (uint32_t *)d;

	for (; n >= 4U; n -= 4U) {
		*dl++ = w;
	}
	d = (uint8_t *)dl;
	while (n-- > 0U) {
		*d++ = v;
	}
}

#if defined(__m68k__)
/* 40 bytes per movem.l pair: ~16 clocks per long instead of 20-28. */
void mtr_copy_up(void *dst, const void *src, size_t n)
{
	uint32_t cnt = n / 40U;

	if (cnt == 0U) {
		return;
	}
	__asm__ volatile("1:\n\t"
			 "movem.l (%[s])+,%%d1-%%d7/%%a2-%%a4\n\t"
			 "movem.l %%d1-%%d7/%%a2-%%a4,(%[d])\n\t"
			 "lea 40(%[d]),%[d]\n\t"
			 "subq.l #1,%[c]\n\t"
			 "bne.s 1b"
			 : [s] "+a"(src), [d] "+a"(dst), [c] "+d"(cnt)
			 :
			 : "d1", "d2", "d3", "d4", "d5", "d6", "d7", "a2", "a3", "a4", "cc",
			   "memory");
}

void mtr_copy_down(void *dst, const void *src, size_t n)
{
	uint32_t cnt = n / 40U;
	uint8_t *d = (uint8_t *)dst + n;
	const uint8_t *s = (const uint8_t *)src + n;

	if (cnt == 0U) {
		return;
	}
	__asm__ volatile("1:\n\t"
			 "lea -40(%[s]),%[s]\n\t"
			 "movem.l (%[s]),%%d1-%%d7/%%a2-%%a4\n\t"
			 "movem.l %%d1-%%d7/%%a2-%%a4,-(%[d])\n\t"
			 "subq.l #1,%[c]\n\t"
			 "bne.s 1b"
			 : [s] "+a"(s), [d] "+a"(d), [c] "+d"(cnt)
			 :
			 : "d1", "d2", "d3", "d4", "d5", "d6", "d7", "a2", "a3", "a4", "cc",
			   "memory");
}

void mtr_clear(void *dst, size_t n)
{
	uint32_t cnt = n / 40U;
	uint8_t *d = (uint8_t *)dst + n;

	if (cnt == 0U) {
		return;
	}
	__asm__ volatile("moveq #0,%%d1\n\t"
			 "move.l %%d1,%%d2\n\t"
			 "move.l %%d1,%%d3\n\t"
			 "move.l %%d1,%%d4\n\t"
			 "move.l %%d1,%%d5\n\t"
			 "move.l %%d1,%%d6\n\t"
			 "move.l %%d1,%%d7\n\t"
			 "move.l %%d1,%%a2\n\t"
			 "move.l %%d1,%%a3\n\t"
			 "move.l %%d1,%%a4\n"
			 "1:\n\t"
			 "movem.l %%d1-%%d7/%%a2-%%a4,-(%[d])\n\t"
			 "subq.l #1,%[c]\n\t"
			 "bne.s 1b"
			 : [d] "+a"(d), [c] "+d"(cnt)
			 :
			 : "d1", "d2", "d3", "d4", "d5", "d6", "d7", "a2", "a3", "a4", "cc",
			   "memory");
}
#else
void mtr_copy_up(void *dst, const void *src, size_t n)
{
	memmove(dst, src, n);
}

void mtr_copy_down(void *dst, const void *src, size_t n)
{
	memmove(dst, src, n);
}

void mtr_clear(void *dst, size_t n)
{
	memset(dst, 0, n);
}
#endif
