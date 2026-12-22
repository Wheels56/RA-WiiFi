/* wo_heap.c: first-fit heap with boundary tags and coalescing.
 *
 * Each block starts with an 8-byte header: its size (header included, a
 * multiple of 8, low bit = in use) and the size of the block before it, so a
 * freed block can merge with both neighbours. rcheevos makes a few hundred
 * allocations per game, so a linear first-fit search is plenty fast.
 *
 * The heap can span several separate pieces of memory (wo_heap_add): on the
 * Wii, MLOAD's area plus the unclaimed IOS memory the module maps itself. Each
 * piece has its own chain of blocks; they are searched in the order added. */
#include "wo_heap.h"

typedef struct { uint32_t size, prev; } hdr;

#define USED     1u
#define HSIZE    ((uint32_t)sizeof(hdr))
#define BSIZE(h) ((h)->size & ~USED)

#define MAXREG 24
static struct { uint8_t *base, *end; } h_reg[MAXREG];
static uint32_t h_nreg;
static uint32_t h_size, h_used, h_peak, h_fail;

static void copy_bytes(void *d, const void *s, size_t n)
{
	uint8_t *dp = d;
	const uint8_t *sp = s;
	while (n--) *dp++ = *sp++;
}

static uint8_t *end_of(const void *p)
{
	uint32_t i;
	for (i = 0; i < h_nreg; i++)
		if ((const uint8_t *)p >= h_reg[i].base && (const uint8_t *)p < h_reg[i].end)
			return h_reg[i].end;
	return 0;
}

static hdr *next_in(hdr *h, const uint8_t *end)
{
	uint8_t *n = (uint8_t *)h + BSIZE(h);
	return n < end ? (hdr *)n : 0;
}

static hdr *prev_of(hdr *h)
{
	return h->prev ? (hdr *)((uint8_t *)h - h->prev) : 0;
}

void wo_heap_init(void *mem, size_t size)
{
	h_nreg = 0;
	h_size = h_used = h_peak = h_fail = 0;
	wo_heap_add(mem, size);
}

int wo_heap_add(void *mem, size_t size)
{
	uintptr_t a = ((uintptr_t)mem + 7u) & ~(uintptr_t)7u;
	hdr *h;
	if (h_nreg >= MAXREG || size < 64 + (a - (uintptr_t)mem))
		return 0;
	size -= a - (uintptr_t)mem;
	size &= ~(size_t)7u;
	h_reg[h_nreg].base = (uint8_t *)a;
	h_reg[h_nreg].end = (uint8_t *)a + size;
	h_nreg++;
	h_size += (uint32_t)size;
	h = (hdr *)a;
	h->size = (uint32_t)size;
	h->prev = 0;
	return 1;
}

void *wo_malloc(size_t n)
{
	uint32_t need, i;
	hdr *h;
	if (!h_nreg || n > 0x7FFFFFF0u)
		return 0;
	need = ((uint32_t)n + HSIZE + 7u) & ~7u;
	if (need < 16) need = 16;
	for (i = 0; i < h_nreg; i++) {
		const uint8_t *end = h_reg[i].end;
		for (h = (hdr *)h_reg[i].base; h; h = next_in(h, end)) {
			if (h->size & USED || h->size < need)
				continue;
			if (h->size - need >= 16) {            /* split off the rest */
				hdr *r = (hdr *)((uint8_t *)h + need), *after;
				r->size = h->size - need;
				r->prev = need;
				after = next_in(r, end);
				if (after) after->prev = r->size;
				h->size = need;
			}
			h->size |= USED;
			h_used += BSIZE(h);
			if (h_used > h_peak) h_peak = h_used;
			return h + 1;
		}
	}
	h_fail++;
	return 0;
}

void wo_free(void *p)
{
	hdr *h, *n, *pv;
	const uint8_t *end;
	if (!p)
		return;
	h = (hdr *)p - 1;
	end = end_of(h);
	if (!end)
		return;                                /* not ours */
	h->size &= ~USED;
	h_used -= h->size;
	n = next_in(h, end);
	if (n && !(n->size & USED)) {              /* merge with the next block */
		h->size += n->size;
		n = next_in(h, end);
		if (n) n->prev = h->size;
	}
	pv = prev_of(h);
	if (pv && !(pv->size & USED)) {            /* and with the previous one */
		pv->size += h->size;
		n = next_in(pv, end);
		if (n) n->prev = pv->size;
	}
}

void *wo_calloc(size_t n, size_t m)
{
	size_t total = n * m, i;
	uint8_t *p;
	if (m && total / m != n)
		return 0;
	p = wo_malloc(total);
	if (p)
		for (i = 0; i < total; i++) p[i] = 0;
	return p;
}

void *wo_realloc(void *p, size_t n)
{
	hdr *h, *nx;
	uint32_t need, have;
	const uint8_t *end;
	void *q;
	if (!p)
		return wo_malloc(n);
	if (!n) {
		wo_free(p);
		return 0;
	}
	h = (hdr *)p - 1;
	end = end_of(h);
	if (!end)
		return 0;
	have = BSIZE(h);
	need = ((uint32_t)n + HSIZE + 7u) & ~7u;
	if (need < 16) need = 16;
	if (need <= have) {                        /* shrinking: give the tail back */
		if (have - need >= 64) {
			hdr *r = (hdr *)((uint8_t *)h + need), *after;
			r->size = (have - need) | USED;
			r->prev = need;
			after = next_in(r, end);
			if (after) after->prev = have - need;
			h->size = need | USED;
			wo_free(r + 1);                        /* (merges with a free block after it) */
		}
		return p;
	}
	nx = next_in(h, end);
	if (nx && !(nx->size & USED) && have + nx->size >= need) {
		/* grow into the free block after this one */
		uint32_t total = have + nx->size;
		hdr *after;
		if (total - need >= 16) {
			hdr *r = (hdr *)((uint8_t *)h + need);
			r->size = total - need;
			r->prev = need;
			after = next_in(r, end);
			if (after) after->prev = r->size;
			h->size = need | USED;
		} else {
			h->size = total | USED;
			after = next_in(h, end);
			if (after) after->prev = total;
		}
		h_used += BSIZE(h) - have;
		if (h_used > h_peak) h_peak = h_used;
		return p;
	}
	q = wo_malloc(n);
	if (!q)
		return 0;
	copy_bytes(q, p, have - HSIZE);
	wo_free(p);
	return q;
}

char *wo_strdup(const char *s)
{
	size_t n = 0;
	char *d;
	while (s[n]) n++;
	d = wo_malloc(n + 1);
	if (d) copy_bytes(d, s, n + 1);
	return d;
}

void wo_heap_get_stats(wo_heap_stats *st)
{
	hdr *h;
	uint32_t i;
	st->size = h_size;
	st->used = h_used;
	st->peak = h_peak;
	st->failures = h_fail;
	st->largest_free = 0;
	st->blocks = 0;
	st->regions = h_nreg;
	for (i = 0; i < h_nreg; i++)
		for (h = (hdr *)h_reg[i].base; h; h = next_in(h, h_reg[i].end)) {
			st->blocks++;
			if (!(h->size & USED) && h->size > st->largest_free)
				st->largest_free = h->size;
		}
}
