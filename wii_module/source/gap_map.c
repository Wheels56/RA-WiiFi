/* gap_map.c: 388 KB that no IOS module claims.
 *
 * IOS56's kernel leaves the block out of its page table. It sits in the same 1 MB section as this module,
 * so mapping it means filling in its 4 KB page entries with the settings of one of this module's own data
 * pages, in kernel mode through MLOAD's call SWI. The Wii-only module does the same for its heap
 * (wiionly/wo_map.c, which has the whole story and the tests); this is the one block of it needed here.
 *
 * Nothing is changed unless the section's table is where we expect it and none of the pages is in use. */
#include "gap_map.h"
#include "swi_mload.h"
#include "syscalls.h"

#define GAP_LO 0x1366F000u
#define GAP_HI 0x136D0000u

static u32 g_res[8] __attribute__((aligned(32)));   /* [0]: 1 = mapped, else why not */

/* memory the kernel's own map covers 1:1, where a page table can be read in kernel mode */
#define PT_OK(a) (((a) >= 0x10000000u && (a) < 0x13620000u) || ((a) >= 0x13850000u && (a) < 0x138A0000u) || \
                  ((a) >= 0x138F0000u && (a) < 0x139B0000u) || ((a) >= 0x13C40000u && (a) < 0x13CC0000u))

/* ARM code, no calls: it runs in the kernel's mode. */
__attribute__((target("arm"), noinline)) static s32 gap_kernel(void *in, void *out)
{
	u32 *res = (u32 *)out;
	u32 dacr, base, l1, tmpl, a, n = 0;
	volatile u32 *t;
	(void)in;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));   /* as MLOAD's own copy does */
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(base));
	base &= 0xFFFFC000u;
	res[0] = 2;
	if (!PT_OK(base)) goto out;
	l1 = ((volatile u32 *)base)[0x136];
	res[0] = 3;
	if ((l1 & 3u) != 1u || !PT_OK(l1 & 0xFFFFFC00u)) goto out;
	t = (volatile u32 *)(l1 & 0xFFFFFC00u);
	tmpl = t[((u32)g_res >> 12) & 0xFFu];
	res[0] = 4;
	if (((u32)g_res >> 20) != 0x136u || (tmpl & 3u) != 2u) goto out;      /* need a small page */
	for (a = GAP_LO; a < GAP_HI; a += 0x1000u)
		if (t[(a >> 12) & 0xFFu] & 3u) n++;
	res[0] = 5;
	if (n) goto out;                                   /* someone has it */
	for (a = GAP_LO; a < GAP_HI; a += 0x1000u)
		t[(a >> 12) & 0xFFu] = a | (tmpl & 0xFFFu);
	for (a = 0; a < 1024; a += 32)                     /* the walker reads memory, not the cache */
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"((u32)t + a));
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0));        /* drain the write buffer */
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(0));         /* forget old translations */
	res[0] = 1;
out:
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	return 0;
}

u8 *ra_gap_memory(u32 *size)
{
	static u8 *mem;
	static u8 done;
	u32 a;
	*size = GAP_HI - GAP_LO;
	if (done)
		return mem;
	done = 1;
	Swi_CallFunc(gap_kernel, (void *)0, g_res);
	if (g_res[0] != 1u)
		return mem;
	for (a = GAP_LO; a < GAP_HI; a += 0x1000u) {       /* each page: written and read back, both ways */
		volatile u32 *w = (volatile u32 *)a, *e = (volatile u32 *)(a + 0xFFCu);
		*w = a ^ 0x5A5A5A5Au;
		*e = ~a;
		if (*w != (a ^ 0x5A5A5A5Au) || *e != ~a)
			return mem;
		*w = ~a;
		*e = a ^ 0x5A5A5A5Au;
		if (*w != ~a || *e != (a ^ 0x5A5A5A5Au))
			return mem;
	}
	mem = (u8 *)GAP_LO;
	return mem;
}
