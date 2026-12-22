/* wo_map.c: give the rcheevos heap the IOS memory no module claims.
 *
 * IOS56's kernel leaves these gaps out of the page table, so even a kernel-mode
 * read faults (gap test A). The gaps sit in 1 MB sections that already have a
 * coarse page table in our access domain, so mapping one means filling in its
 * 4 KB page entries with the same settings as one of this module's own data
 * pages. That runs in kernel mode through MLOAD's call SWI. Gap tests D and E
 * mapped the 8 big blocks below, filled them and watched them through 7 minutes
 * of play: 0 words changed, and user-mode use worked. Test F adds the 12 small
 * blocks (WO_MAP_SMALL).
 *
 * A block is used only if its section's table is in our domain, where we expect
 * it, and none of its pages is mapped already; then each page is written and
 * read back before the heap gets it. */
#include "wo_map.h"
#include "wo_heap.h"
#include "swi_mload.h"
#include "syscalls.h"

#ifndef WO_MAP_SMALL
#define WO_MAP_SMALL 1           /* gap test F passed (20 blocks, 14 rounds, 0 changed words) */
#endif

static const u32 blk_lo[] = { 0x13620000u, 0x1366F000u, 0x1379D000u, 0x137DB000u, 0x138B7000u,
                              0x13AE0000u, 0x13B00000u, 0x13F74000u
#if WO_MAP_SMALL
                            , 0x1383F000u, 0x138AC000u, 0x139E5000u, 0x13A03000u, 0x13A60000u,
                              0x13A95000u, 0x13AB7000u, 0x13D76000u, 0x13D88000u, 0x13DA1000u,
                              0x13EA5000u, 0x13ECA000u
#endif
};
static const u32 blk_hi[] = { 0x13660000u, 0x136D0000u, 0x137B5000u, 0x13800000u, 0x138F0000u,
                              0x13B00000u, 0x13B40000u, 0x14000000u
#if WO_MAP_SMALL
                            , 0x13843000u, 0x138B0000u, 0x139F0000u, 0x13A10000u, 0x13A70000u,
                              0x13AA0000u, 0x13AC0000u, 0x13D80000u, 0x13D90000u, 0x13DB0000u,
                              0x13EB0000u, 0x13ED0000u
#endif
};
#define NBLK (sizeof blk_lo / sizeof blk_lo[0])

typedef struct {
	u32 ttbr, err, tmpl, our_dom;
	u32 state[NBLK];
} map_info;
static map_info g_map __attribute__((aligned(32)));

/* memory the kernel's own map covers 1:1, where a page table can be read in
 * kernel mode (from IOS56's static map) */
#define PT_OK(a) (((a) >= 0x10000000u && (a) < 0x13600000u) || ((a) >= 0x13600000u && (a) < 0x13620000u) || \
                  ((a) >= 0x13850000u && (a) < 0x138A0000u) || ((a) >= 0x138F0000u && (a) < 0x139B0000u) || \
                  ((a) >= 0x13C40000u && (a) < 0x13CC0000u) || ((a) < 0x04000000u))

/* in = 0: read the page table base and our own data page's entry; in = 1 + i:
 * map block i. ARM code, no calls: it runs in the kernel's mode. */
__attribute__((target("arm"), noinline)) static s32 map_kernel(void *in, void *out)
{
	map_info *p = (map_info *)out;
	u32 req = (u32)in, dacr, base, l1, l2, a, b, n, i, va;
	volatile u32 *t;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));   /* as MLOAD's own copy does */
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(p->ttbr));
	base = p->ttbr & 0xFFFFC000u;
	if (!PT_OK(base)) { p->err = 1; goto out; }
	if (req == 0) {
		l1 = ((volatile u32 *)base)[0x136];
		if ((l1 & 3u) != 1u || !PT_OK(l1 & 0xFFFFFC00u)) { p->err = 2; goto out; }
		p->our_dom = (l1 >> 5) & 15u;
		va = (u32)&g_map & 0xFFFFF000u;
		p->tmpl = ((volatile u32 *)(l1 & 0xFFFFFC00u))[(va >> 12) & 0xFFu];
		if ((va >> 20) != 0x136u || (p->tmpl & 3u) != 2u) p->err = 4;    /* need a small page */
		goto out;
	}
	i = req - 1;
	if (i >= NBLK || p->err || !p->tmpl) goto out;
	a = blk_lo[i]; b = blk_hi[i];
	l1 = ((volatile u32 *)base)[a >> 20];
	if ((l1 & 3u) != 1u) { p->state[i] = 2; goto out; }
	if (((l1 >> 5) & 15u) != p->our_dom) { p->state[i] = 3; goto out; }
	l2 = l1 & 0xFFFFFC00u;
	if (!PT_OK(l2)) { p->state[i] = 5; goto out; }
	t = (volatile u32 *)l2;
	for (n = 0; a < b; a += 0x1000u)
		if (t[(a >> 12) & 0xFFu] & 3u) n++;
	if (n) { p->state[i] = 4; goto out; }
	for (a = blk_lo[i]; a < b; a += 0x1000u)
		t[(a >> 12) & 0xFFu] = a | (p->tmpl & 0xFFFu);
	for (a = 0; a < 1024; a += 32)                     /* the walker reads memory, not the cache */
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"(l2 + a));
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0));        /* drain the write buffer */
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(0));         /* forget old translations */
	p->state[i] = 1;
out:
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	return 0;
}

/* cache check (kernel mode, ARM code, no calls): in = {n, addr...}, out = {ctrl, desc...} */
__attribute__((target("arm"), noinline)) static s32 probe_kernel(void *in, void *out)
{
	const u32 *a = (const u32 *)in;
	u32 *o = (u32 *)out, dacr, base, i, d;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(o[0]));
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(base));
	base &= 0xFFFFC000u;
	for (i = 1; i <= a[0]; i++) {
		d = PT_OK(base) ? ((volatile u32 *)base)[a[i] >> 20] : 0;
		if ((d & 3u) == 1u)
			d = PT_OK(d & 0xFFFFFC00u) ? ((volatile u32 *)(d & 0xFFFFFC00u))[(a[i] >> 12) & 0xFFu] : 0xEEEEu;
		o[i] = d;
	}
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	return 0;
}

void wo_map_probe(const u32 *a, u32 n, u32 *out)
{
	static u32 in[12] __attribute__((aligned(32))), res[12] __attribute__((aligned(32)));
	u32 i;
	if (n > 11) n = 11;
	in[0] = n;
	for (i = 0; i < n; i++) in[1 + i] = a[i];
	os_sync_after_write(in, sizeof in);
	Swi_CallFunc(probe_kernel, in, res);
	os_sync_before_read(res, sizeof res);
	for (i = 0; i <= n; i++) out[i] = res[i];
}

/* each page: two words written and read back, both ways round */
static int block_works(u32 lo, u32 hi)
{
	u32 a;
	for (a = lo; a < hi; a += 0x1000u) {
		volatile u32 *w = (volatile u32 *)a, *e = (volatile u32 *)(a + 0xFFCu);
		*w = a ^ 0x5A5A5A5Au; *e = ~a;
		if (*w != (a ^ 0x5A5A5A5Au) || *e != ~a) return 0;
		*w = ~a; *e = a ^ 0x5A5A5A5Au;
		if (*w != ~a || *e != (a ^ 0x5A5A5A5Au)) return 0;
	}
	return 1;
}

void wo_map_add_to_heap(wo_map_result *r)
{
	u32 i;
	r->blocks = r->added = r->kb = 0;
	r->err = 0;
	r->ttbr = 0;
	Swi_CallFunc(map_kernel, (void *)0, &g_map);
	r->err = g_map.err;
	r->ttbr = g_map.ttbr;
	if (g_map.err) return;
	for (i = 0; i < NBLK; i++) {
		r->blocks++;
		Swi_CallFunc(map_kernel, (void *)(1 + i), &g_map);
		if (g_map.state[i] != 1) continue;
		if (!block_works(blk_lo[i], blk_hi[i])) { g_map.state[i] = 6; continue; }
		os_sync_after_write((void *)blk_lo[i], blk_hi[i] - blk_lo[i]);
		if (wo_heap_add((void *)blk_lo[i], blk_hi[i] - blk_lo[i])) {
			r->added++;
			r->kb += (blk_hi[i] - blk_lo[i]) >> 10;
		}
	}
}

u32 wo_map_state(u32 i)
{
	return i < NBLK ? g_map.state[i] : 0;
}
