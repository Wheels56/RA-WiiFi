/* gc_mem.h: the watched bytes of the GameCube's memory, as of the frame being checked.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * 24 MB in 256-byte pages, made when a byte in them is first watched; everything else
 * reads as 0. Values are built as rcheevos wants them: byte 0 lowest. */
#ifndef GC_MEM_H
#define GC_MEM_H
#include <stdint.h>

#define GC_MEM_SIZE 0x01800000u
typedef struct {
	uint8_t val[256];
	uint32_t have[8];
	uint32_t cell[8];                     /* gc_update.c: who reads each 32 bytes */
} gc_page;
typedef struct { gc_page *page[256]; } gc_block;
extern gc_block *gc_top[GC_MEM_SIZE >> 16];
extern gc_page *const gc_no_page;             /* stands for every page not made */

static inline gc_page *gc_page_of(uint32_t a) { return gc_top[a >> 16]->page[(a >> 8) & 255u]; }

#ifdef GC_CHECK                               /* test build: does a check ever read what was never recorded? */
extern uint32_t gc_in_check, gc_unknown, gc_unknown_at;
#endif

static inline uint32_t gc_peek(uint32_t a, uint32_t n)
{
	uint32_t o = a & 255u, v = 0, i;
#ifdef GC_CHECK
	if (gc_in_check && a < GC_MEM_SIZE && a + n <= GC_MEM_SIZE)
		for (i = 0; i < n; i++)
			if (!(gc_page_of(a + i)->have[((a + i) & 255u) >> 5] >> ((a + i) & 31u) & 1u)) { gc_unknown++; gc_unknown_at = a + i; }
#endif
	if (a >= GC_MEM_SIZE || n > 4u || a + n > GC_MEM_SIZE)
		return 0;
	if (o + n <= 256u) {
		const uint8_t *b = gc_page_of(a)->val + o;
		if (n == 1u) return b[0];
		if (n == 4u && !(o & 3u)) {
			v = *(const uint32_t *)b;                  /* big-endian: b0 b1 b2 b3 */
			v = ((v & 0xFF00FF00u) >> 8) | ((v & 0x00FF00FFu) << 8);
			return (v >> 16) | (v << 16);
		}
		if (n == 2u) return b[0] | ((uint32_t)b[1] << 8);
		for (i = 0; i < n; i++) v |= (uint32_t)b[i] << (8u * i);
		return v;
	}
	for (i = 0; i < n; i++)
		v |= (uint32_t)gc_page_of(a + i)->val[(a + i) & 255u] << (8u * i);
	return v;
}
#endif
