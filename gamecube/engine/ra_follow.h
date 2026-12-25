/*
 * ra_follow.h: following a set's pointers in the moment a frame is recorded.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The recorder reads a list of addresses. A pointer that moves leads to bytes that aren't on
 * it, and asking for them afterwards would give a later moment's values. So the recorder knows
 * how the set's pointers are worked out (the plan, made once by gc_update.c), works them out
 * itself, and adds every byte that isn't on the list to the same frame, with its address.
 *
 * Three programs share this: the engine (makes the plan), the kernel (keeps the table of what
 * is on the list; walks when the agent can't) and the agent on the game's processor (walks).
 * All of them big-endian. The includer defines raf_u32, raf_u16 and raf_u8.
 */
#ifndef RA_FOLLOW_H
#define RA_FOLLOW_H

#define RAF_NODES  2048u
#define RAF_LEAVES 4096u
#define RAF_LINES  4096u               /* a power of 2 */
#define RAF_FILL   3072u               /* more lines aren't entered: their bytes are sent although listed */
#define RAF_EX     0x2A00u             /* room for one frame's added bytes, its length included */
#define RAF_SLOTS  3u
#define RAF_RAM    0x01800000u
#define RAF_NONE   0xFFFFu
#define RAF_CUT    0x8000u             /* in a length: there was more */
#define RAF_RUN    64u                 /* most bytes of one leaf */

/* A value: from memory, or worked out from earlier ones. A missing input is the constant k. */
enum { RAF_READ,                       /* n bytes at a + b (byte 0 lowest); 0 outside the RAM */
       RAF_ADD, RAF_SUB, RAF_RSUB, RAF_AND, RAF_XOR, RAF_MUL, RAF_DIV, RAF_MOD,
       RAF_VIEW,                       /* a turned around if b, then >> n, then & k */
       RAF_PREV,                       /* a, one frame earlier */
       RAF_PRIOR };                    /* the last value of a that was another one */
typedef struct {
	raf_u32 k;
	raf_u16 a, b;
	raf_u8 op, n;
	raf_u16 leaves;                /* how many of the leaves (in order) are read at this value + off */
} raf_node;

typedef struct {
	raf_u32 nodes, leaves, pad[6];
	raf_node node[RAF_NODES];
	raf_u32 off[RAF_LEAVES];
	raf_u8 len[RAF_LEAVES];
	raf_u32 line[RAF_LINES][2];    /* on the list: address / 32 + 1, a bit per byte. By raf_slot */
	raf_u8 ex[RAF_SLOTS][RAF_EX];  /* length (32 bits), then each: (bytes - 1) << 25 | address, the bytes */
} raf_area;

/* the walker's own */
typedef struct { raf_u32 *v, *prev, *base, *ok; } raf_state;   /* ok: a bit each: its leaves are all listed at "base" */

static inline raf_u32 raf_slot(raf_u32 line) { return (line * 0x9E3779B1u) >> 20; }

/* The byte goes on the list (kernel). 0 = the table is as full as it may get. */
static inline raf_u32 raf_enter(raf_area *p, raf_u32 a, raf_u32 *lines)
{
	raf_u32 t = (a >> 5) + 1u, s = raf_slot(t);
	while (p->line[s][0] != t) {
		if (!p->line[s][0]) {
			if (*lines >= RAF_FILL) return 0;
			++*lines;
			p->line[s][0] = t;
			break;
		}
		s = (s + 1u) & (RAF_LINES - 1u);
	}
	p->line[s][1] |= 1u << (a & 31u);
	return s + 1u;
}

/* Is this byte range on the list? (outside the RAM counts as yes) */
static inline int raf_listed(const raf_area *p, raf_u32 a, raf_u32 n)
{
	while (n) {
		raf_u32 o = a & 31u, m = 32u - o < n ? 32u - o : n, w, s;
		if (a >= RAF_RAM) {            /* (a range may go on at 0) */
			if (a + n >= n) return 1;
			n += a; a = 0;
			continue;
		}
		w = (m == 32u ? 0xFFFFFFFFu : (1u << m) - 1u) << o;
		for (s = raf_slot((a >> 5) + 1u); p->line[s][0] != (a >> 5) + 1u; s = (s + 1u) & (RAF_LINES - 1u))
			if (!p->line[s][0]) return 0;
		if (w & ~p->line[s][1]) return 0;
		a += m; n -= m;
	}
	return 1;
}

#ifdef RAF_BYTE                        /* RAF_BYTE(address): a byte of the game's memory, now */
typedef struct { raf_u8 *out; raf_u32 at, cut; } raf_out;

static void raf_add(raf_out *o, raf_u32 a, raf_u32 n)
{
	raf_u32 h, i;
	if (a >= RAF_RAM && a + n < n) { n += a; a = 0; }
	if (a >= RAF_RAM || !n) return;
	if (n > RAF_RAM - a) n = RAF_RAM - a;
	if (o->at + 4u + n > RAF_EX - 4u) { o->cut = RAF_CUT; return; }
	h = (n - 1u) << 25 | a;
	for (i = 0; i < 4u; i++) o->out[o->at++] = (raf_u8)(h >> (24u - 8u * i));
	for (i = 0; i < n; i++) o->out[o->at++] = RAF_BYTE(a + i);
}

/* One frame. out: RAF_EX - 4 bytes. Returns the length, with RAF_CUT if not everything fitted.
 * fresh: the list was made anew, or this is the first walk. */
static raf_u32 raf_walk(const raf_area *p, const raf_state *s, raf_u8 *out, int fresh)
{
	raf_u32 i, k, l = 0;
	raf_out o;
	o.out = out; o.at = 0; o.cut = 0;
	if (fresh) for (i = 0; i < (RAF_NODES + 31u) / 32u; i++) s->ok[i] = 0;
	for (i = 0; i < p->nodes; i++) {
		const raf_node *n = &p->node[i];
		raf_u32 a = n->a < i ? s->v[n->a] : n->k, b = n->b < i ? s->v[n->b] : n->k, v = 0;
		switch (n->op) {
		case RAF_READ:
			if (n->a != RAF_NONE) a += b;
			if (!raf_listed(p, a, n->n)) raf_add(&o, a, n->n);
			if (a < RAF_RAM && a + n->n <= RAF_RAM)
				for (k = 0; k < n->n; k++) v |= (raf_u32)RAF_BYTE(a + k) << (8u * k);
			break;
		case RAF_ADD:  v = a + b; break;
		case RAF_SUB:  v = a - b; break;
		case RAF_RSUB: v = b - a; break;
		case RAF_AND:  v = a & b; break;
		case RAF_XOR:  v = a ^ b; break;
		case RAF_MUL:  v = a * b; break;
		case RAF_DIV:  v = b ? a / b : 0; break;
		case RAF_MOD:  v = b ? a % b : 0; break;
		case RAF_VIEW:
			if (n->b) a = a >> 24 | (a >> 8 & 0xFF00u) | (a & 0xFF00u) << 8 | a << 24;
			v = a >> n->n & n->k;
			break;
		case RAF_PREV: v = n->a < i ? s->prev[n->a] : 0; break;
		case RAF_PRIOR: v = n->a < i && s->prev[n->a] != a ? s->prev[n->a] : s->v[i]; break;
		default: break;
		}
		s->prev[i] = s->v[i];
		s->v[i] = v;
		if (n->leaves && !((s->ok[i >> 5] >> (i & 31u) & 1u) && s->base[i] == v)) {
			raf_u32 all = 1;
			for (k = l; k < l + n->leaves; k++)
				if (!raf_listed(p, v + p->off[k], p->len[k])) { raf_add(&o, v + p->off[k], p->len[k]); all = 0; }
			s->base[i] = v;
			if (all) s->ok[i >> 5] |= 1u << (i & 31u); else s->ok[i >> 5] &= ~(1u << (i & 31u));
		}
		l += n->leaves;
	}
	return o.at | o.cut;
}
#endif
#endif
