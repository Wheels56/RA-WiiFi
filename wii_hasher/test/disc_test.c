/* The hasher's disc start-up against a pretend drive that needs a while to answer.
 * python disc_test.py cuts the disc part out of source/drives.c as disc_part.h. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32; typedef uint64_t u64; typedef uint8_t u8;
typedef struct { int nf; int (*read)(void *, uint64_t, void *, uint32_t); } image;
#define ATTRIBUTE_ALIGN(n) __attribute__((aligned(n)))
#define memalign(a, n) malloc(n)
static void DCInvalidateRange(void *p, u32 n) { (void)p; (void)n; }
static volatile u32 regs[16], hw = 0xFFFFFFFF;
static u64 now_us; static u32 first_ms, id_ms, id_err; static int fresh, busy, bad, resets; static u64 done_at; static u32 cur;
static u64 gettime(void) { return now_us; }
#define ticks_to_millisecs(t) ((t) / 1000)
static void *g_id;
static void step(void)
{
	if (!busy && (regs[7] & 1)) {
		busy = 1; cur = regs[2];
		done_at = now_us + 1000ull * (fresh ? first_ms : 1) + (cur == 0xA8000040 ? 1000ull * id_ms : 0); fresh = 0;
	}
	if (busy && regs[2] != cur) bad++;                 /* a command written over a running one */
	if (busy && now_us >= done_at) {
		busy = 0; regs[7] &= ~1u; regs[0] = 0;
		if (cur == 0xE0000000) regs[8] = id_err && !fresh ? id_err : 0;
		if (cur == 0xA8000040) { if (id_err) regs[0] = 4; else if (g_id) { u8 m[4] = { 0x5D, 0x1C, 0x9E, 0xA3 }; memcpy((u8 *)g_id + 0x18, m, 4); } }
	}
}
static void usleep(u32 us) { step(); now_us += us; step(); }
#undef DI
#include "disc_part.h"
int main(void)
{
	static const struct { const char *n; u32 first, id, err; int want; } t[] = {
		{ "answers at once", 0, 1, 0, 0 }, { "first answer after 1.5 s", 1500, 500, 0, 0 },
		{ "first answer after 6 s", 6000, 3000, 0, 0 }, { "first answer after 15 s", 15000, 9000, 0, 0 },
		{ "lid open", 100, 1, 0x01023A00, -2 }, { "no disc", 3000, 1, 0x00023A00, -2 },
		{ "can't read the disc", 3000, 9000, 0x05030200, -4 }, { "never answers", 9000000, 1, 0, -1 } };
	int i, wrong = 0;
	for (i = 0; i < 8; i++) {
		image d; int r; u64 a = now_us;
		memset((void *)regs, 0, sizeof regs); busy = bad = 0; fresh = 1; first_ms = t[i].first; id_ms = t[i].id; id_err = t[i].err;
		r = disc_open(&d); if (r) disc_stop();
		printf("%-26s result %2d (want %2d) after %5.1f s, overwritten commands: %d%s\n", t[i].n, r, t[i].want, (now_us - a) / 1e6, bad, r != t[i].want || bad ? "   WRONG" : "");
		wrong += r != t[i].want || bad;
	}
	return wrong;
}
