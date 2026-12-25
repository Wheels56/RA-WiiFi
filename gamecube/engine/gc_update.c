/* gc_update.c: brings rcheevos' memory values up to date from the bytes that changed.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * rcheevos works out every value a set reads, every frame. The recorder already says which
 * bytes changed, so here each byte leads to the values read from it, each value to the ones
 * worked out from it (pointers) and to the achievements and leaderboards using it. Only those
 * are touched. The results, "changed" and "prior" included, are what rcheevos' own pass gives
 * (GC_CHECK builds compare them after every frame).
 *
 * A pointer may lead to a byte nobody has recorded yet. Then everything is put back, the
 * byte is asked for, and the frame isn't checked. */
#include <stdlib.h>
#include <string.h>
#include "rc_client_internal.h"
#include "rcheevos/rc_internal.h"
#include "gc_update.h"
typedef uint32_t raf_u32; typedef uint16_t raf_u16; typedef uint8_t raf_u8;
#include "ra_follow.h"

#define NONE 0xFFFFFFFFu
typedef struct {
	rc_memref_value_t *v;
	const rc_modified_memref_t *mm;       /* 0 = read at a fixed address */
	uint32_t addr;                        /* what it reads now; NONE = nothing */
	uint8_t n, reads, linked, plain;      /* bytes; reads memory at all; slots in use (bits); all of the bytes, nothing masked */
	uint32_t dep, use;                    /* where its lists start in deps[] and uses[] */
} node;
typedef struct { const rc_memref_t *lo, *hi; uint32_t first; uint32_t step; } chunk;

uint32_t g_rc_mark = 1;                       /* this update's stamp (rc_client.c compares) */
static node *nd;
static uint32_t nn, n_roots;
static chunk *ch; static uint32_t n_ch;
static uint32_t *deps, *uses;                 /* deps: node << 1 | 1 if the frame after matters too */
static uint32_t **use_mark, **use_settle;     /* per user: the stamps to set; uses[]: user << 1 | 1 = reads the previous value */
static uint32_t *sl_next, *sl_prev;           /* 2 slots a node: the 32-byte cells it reads from */
static uint32_t *todo, *done, *next, *next2, words;
static uint32_t *chg, *chg2, n_chg;           /* changed by the last update */
static uint32_t *un_i, n_un; static rc_memref_value_t *un_v;
static int ready, prepared;
uint32_t gu_touched, gu_moved, gu_aborts;

/* ---- the bytes ---- */
static void unlink_slots(uint32_t i)
{
	node *x = &nd[i];
	uint32_t k;
	for (k = 0; k < 2; k++)
		if (x->linked >> k & 1u) {
			uint32_t s = i * 2u + k, a = k ? x->addr + x->n - 1u : x->addr;
			if (sl_prev[s]) sl_next[sl_prev[s] - 1u] = sl_next[s];
			else gc_page_of(a)->cell[(a & 255u) >> 5] = sl_next[s];
			if (sl_next[s]) sl_prev[sl_next[s] - 1u] = sl_prev[s];
		}
	x->linked = 0;
}

static void link_slots(uint32_t i)
{
	node *x = &nd[i];
	uint32_t k, last = x->addr + x->n - 1u;
	if (x->addr == NONE) return;
	for (k = 0; k < 2; k++) {
		uint32_t s = i * 2u + k, a = k ? last : x->addr, *h;
		gc_page *p;
		if (a >= GC_MEM_SIZE || (k && last >> 5 == x->addr >> 5)) continue;
		p = gc_page_of(a);
		if (p == gc_no_page) continue;        /* (no memory for it: the update is given up anyway) */
		h = &p->cell[(a & 255u) >> 5];
		sl_prev[s] = 0; sl_next[s] = *h;
		if (*h) sl_prev[*h - 1u] = s + 1u;
		*h = s + 1u;
		x->linked |= 1u << k;
	}
}

/* a byte became known or changed */
void gu_byte(const gc_page *p, uint32_t a)
{
	uint32_t s = p->cell[(a & 255u) >> 5];
	while (s) {
		uint32_t i = (s - 1u) >> 1;
		if (a - nd[i].addr < nd[i].n) todo[i >> 5] |= 1u << (i & 31u);
		s = sl_next[s - 1u];
	}
}

static int known(uint32_t a, uint32_t n)
{
	int ok = 1;
	if (a >= GC_MEM_SIZE || a + n > GC_MEM_SIZE) return 1;     /* not (all) RAM: 0, as gc_peek has it */
	for (; n; n--, a++)
		if (!(gc_page_of(a)->have[(a & 255u) >> 5] >> (a & 31u) & 1u)) ok = 0;
	return ok;
}

static uint32_t RC_CCONV peek(uint32_t a, uint32_t n, void *ud) { (void)ud; return gc_peek(a, n); }

static uint32_t bytes_of(uint8_t size)
{
	uint8_t s = rc_memref_shared_size(size);
	return s == RC_MEMSIZE_32_BITS ? 4u : s == RC_MEMSIZE_16_BITS ? 2u : 1u;
}

/* where a pointer step reads (the sum rc_get_modified_memref_value makes) */
static uint32_t address_of(const rc_modified_memref_t *m)
{
	rc_typed_value_t a, b;
	uint32_t x, y;
	if (rc_plain_operand(&m->parent, &x) && rc_plain_operand(&m->modifier, &y)) return x + y;
	rc_evaluate_operand(&a, &m->parent, NULL);
	rc_evaluate_operand(&b, &m->modifier, NULL);
	rc_typed_value_add(&a, &b);
	rc_typed_value_convert(&a, RC_VALUE_TYPE_UNSIGNED);
	return a.value.u32;
}

/* ---- one update ---- */
static void note(uint32_t i) { un_i[n_un] = i; un_v[n_un++] = *nd[i].v; }

static int update(void)
{
	uint32_t w, k, missed = 0, n2 = 0;
	n_un = 0;
	g_rc_mark++;
	memset(done, 0, words * 4u);
	memset(next2, 0, words * 4u);
	for (k = 0; k < n_chg; k++) {                  /* "changed" lasts one frame */
		note(chg[k]);
		nd[chg[k]].v->changed = 0;
	}
	for (w = 0; w < words; w++) todo[w] |= next[w];
	for (w = 0; w < words; w++)
		while (todo[w]) {
			uint32_t b = (uint32_t)__builtin_ctz(todo[w]), i = w << 5 | b, nv, d;
			node *x = &nd[i];
			todo[w] &= todo[w] - 1u;
			done[w] |= 1u << b;
			gu_touched++;
			if (x->reads) {
				if (x->mm) {
					uint32_t a = address_of(x->mm);
					if (a != x->addr) { unlink_slots(i); x->addr = a; }
				}
				if (!known(x->addr, x->n)) {
					gu_need(x->addr, x->n);          /* (makes the page too) */
					if (!x->linked) link_slots(i);
					missed = 1;
					continue;
				}
				if (!x->linked) link_slots(i);
				nv = x->plain ? gc_peek(x->addr, x->n) : rc_peek_value(x->addr, x->v->size, peek, 0);
			} else {
				nv = rc_get_modified_memref_value(x->mm, peek, 0);
			}
			if (nv == x->v->value) continue;
			note(i);
			x->v->prior = x->v->value;
			x->v->value = nv;
			x->v->changed = 1;
			chg2[n2++] = i;
			for (d = x->dep; d < x[1].dep; d++) {
				uint32_t t = deps[d] >> 1;
				if (t > i) todo[t >> 5] |= 1u << (t & 31u);
				if (t <= i || (deps[d] & 1u)) next2[t >> 5] |= 1u << (t & 31u);
			}
			for (d = x->use; d < x[1].use; d++) {
				uint32_t u = uses[d];
				if (u & 1u) *use_settle[u >> 1] = g_rc_mark;
				else *use_mark[u >> 1] = g_rc_mark;
			}
		}
	if (missed) {
		while (n_un) { n_un--; *nd[un_i[n_un]].v = un_v[n_un]; }
		for (w = 0; w < words; w++) todo[w] |= done[w];
		gu_aborts++;
		return 0;
	}
	gu_moved += n2;
	{ uint32_t *t = chg; chg = chg2; chg2 = t; n_chg = n2; t = next; next = next2; next2 = t; }
	return 1;
}

int gu_prepare(void)
{
	if (!ready) return 0;
	prepared = update();
	return prepared;
}

/* rc_client_do_frame's own pass is replaced by this */
int gu_client_update(void)
{
	if (!ready) return 0;
	if (!prepared) update();
	prepared = 0;
	return 1;
}

/* a new list: which addresses are read now (also when they aren't known) */
void gu_current(void (*need)(uint32_t a, uint32_t n))
{
	uint32_t i;
	for (i = 0; i < nn; i++)
		if (nd[i].reads && nd[i].addr != NONE) need(nd[i].addr, nd[i].n);
}
void gu_unlink_all(void) { uint32_t i; for (i = 0; i < nn; i++) nd[i].linked = 0; }   /* the pages are gone */
void gu_link_all(void)                                 /* (what each reads is looked at anew) */
{
	uint32_t i;
	for (i = 0; i < nn; i++) if (nd[i].reads) { link_slots(i); todo[i >> 5] |= 1u << (i & 31u); }
}

/* ---- once the game is loaded ---- */
static uint32_t index_of(const rc_memref_t *m)
{
	uint32_t lo = 0, hi = n_ch;
	while (lo < hi) {
		uint32_t mid = (lo + hi) >> 1;
		if (m < ch[mid].lo) hi = mid;
		else if (m >= ch[mid].hi) lo = mid + 1u;
		else return ch[mid].first + (uint32_t)((const char *)m - (const char *)ch[mid].lo) / ch[mid].step;
	}
	return NONE;
}

/* the value an operand reads: its number, NONE = a constant, NONE - 1 = can't be followed */
static uint32_t operand_node(const rc_operand_t *op, uint8_t *kind)
{
	uint32_t i;
	*kind = op->type == RC_OPERAND_RECALL ? op->memref_access_type : op->type;
	if (*kind == RC_OPERAND_FUNC || *kind == RC_OPERAND_RECALL) return NONE - 1u;
	if (!rc_operand_type_is_memref(*kind) || !op->value.memref) return NONE;
	i = index_of(op->value.memref);
	return i == NONE ? NONE - 1u : i;
}

static uint32_t *seen, n_use, pass;
static int use_operand(const rc_operand_t *op, uint32_t user)
{
	uint8_t kind;
	uint32_t i = operand_node(op, &kind);
	if (i == NONE) return 1;
	if (i == NONE - 1u) return 0;
	if (seen[i * 2u] != user + 1u) {
		seen[i * 2u] = user + 1u;
		if (pass) uses[nd[i].use] = user << 1;
		nd[i].use++; n_use++;
	}
	/* "previous" goes back to the value itself one frame later: that frame counts too */
	if (kind == RC_OPERAND_DELTA && seen[i * 2u + 1u] != user + 1u) {
		seen[i * 2u + 1u] = user + 1u;
		if (pass) uses[nd[i].use] = user << 1 | 1u;
		nd[i].use++; n_use++;
	}
	return 1;
}
static int use_sets(const rc_condset_t *cs, uint32_t user)
{
	const rc_condition_t *c;
	int ok = 1;
	for (; cs; cs = cs->next)
		for (c = cs->conditions; c; c = c->next)
			ok &= use_operand(&c->operand1, user) & use_operand(&c->operand2, user);
	return ok;
}
static int use_trigger(const rc_trigger_t *t, uint32_t user)
{
	int ok = 1;
	const rc_condset_t *cs;
	const rc_condition_t *c;
	if (t->requirement)                            /* (alone: its "next" isn't one of the alternatives) */
		for (cs = t->requirement, c = cs->conditions; c; c = c->next)
			ok &= use_operand(&c->operand1, user) & use_operand(&c->operand2, user);
	return ok & use_sets(t->alternative, user);
}

static int all_users(rc_client_game_info_t *game)
{
	rc_client_subset_info_t *s;
	uint32_t u = 0, k, before;
	int ok;
	for (s = game->subsets; s; s = s->next) {
		for (k = 0; k < s->public_.num_achievements; k++, u++) {
			rc_client_achievement_info_t *a = &s->achievements[k];
			if (!a->trigger) continue;
			before = n_use;
			ok = use_trigger(a->trigger, u);
			use_mark[u] = &a->mark; use_settle[u] = &a->settle;
			a->followed = ok && n_use != before;
		}
		for (k = 0; k < s->public_.num_leaderboards; k++, u += 2u) {
			rc_client_leaderboard_info_t *l = &s->leaderboards[k];
			if (!l->lboard) continue;
			before = n_use;                /* its start, submit and cancel; and its value */
			ok = use_trigger(&l->lboard->start, u) & use_trigger(&l->lboard->submit, u) & use_trigger(&l->lboard->cancel, u);
			use_mark[u] = &l->mark_trig;
			l->followed = ok && n_use != before;
			l->followed_value = (uint8_t)use_sets(l->lboard->value.conditions, u + 1u);
			use_mark[u + 1u] = &l->mark_value;
			use_settle[u] = use_settle[u + 1u] = &l->settle;
		}
	}
	return 1;
}

static void starts(int uses_too)                       /* counts -> where each list starts */
{
	uint32_t i, d = 0, u = 0, t;
	for (i = 0; i <= nn; i++) {
		t = nd[i].dep; nd[i].dep = d; d += t;
		if (uses_too) { t = nd[i].use; nd[i].use = u; u += t; }
	}
}
static void back(int uses_too)                         /* filled: each start moved to its end */
{
	uint32_t i;
	for (i = nn; i; i--) {
		if (uses_too) nd[i].use = nd[i - 1u].use; else nd[i].dep = nd[i - 1u].dep;
	}
	if (uses_too) nd[0].use = 0; else nd[0].dep = 0;
}

int gu_make(rc_client_t *client)
{
	rc_client_game_info_t *game = client->game;
	const rc_memrefs_t *ms;
	const rc_memref_list_t *r;
	const rc_modified_memref_list_t *l;
	rc_client_subset_info_t *s;
	uint32_t i, k, n = 0, users = 0;
	if (ready) return 1;                           /* (one game a session) */
	if (!game || !game->runtime.memrefs) return 0;
	ms = game->runtime.memrefs;
	for (r = &ms->memrefs; r; r = r->next) { nn += r->count; n_ch++; }
	n_roots = nn;
	for (l = &ms->modified_memrefs; l; l = l->next) { nn += l->count; n_ch++; }
	words = (nn + 31u) >> 5;
	for (s = game->subsets; s; s = s->next) users += s->public_.num_achievements + 2u * s->public_.num_leaderboards;
#define GET(p, count) if (!((p) = calloc((count) + 1u, sizeof *(p)))) return 0
	GET(nd, nn + 1u); GET(ch, n_ch); GET(sl_next, nn * 2u); GET(sl_prev, nn * 2u);
	GET(todo, words); GET(done, words); GET(next, words); GET(next2, words);
	GET(chg, nn); GET(chg2, nn); GET(un_i, nn * 2u); GET(un_v, nn * 2u);
	GET(use_mark, users); GET(use_settle, users); GET(seen, nn * 2u);
	n_ch = 0;
	for (r = &ms->memrefs; r; r = r->next) {
		ch[n_ch].lo = r->items; ch[n_ch].hi = r->items + r->count; ch[n_ch].first = n; ch[n_ch++].step = sizeof *r->items;
		for (k = 0; k < r->count; k++, n++) {
			nd[n].v = (rc_memref_value_t *)&r->items[k].value;
			nd[n].addr = r->items[k].address;
			nd[n].n = (uint8_t)bytes_of(nd[n].v->size);
			nd[n].plain = nd[n].v->size == RC_MEMSIZE_8_BITS || nd[n].v->size == RC_MEMSIZE_16_BITS || nd[n].v->size == RC_MEMSIZE_32_BITS;
			nd[n].reads = nd[n].v->type != RC_VALUE_TYPE_NONE;
		}
	}
	for (l = &ms->modified_memrefs; l; l = l->next) {
		ch[n_ch].lo = &l->items->memref; ch[n_ch].hi = (const rc_memref_t *)(l->items + l->count);
		ch[n_ch].first = n; ch[n_ch++].step = sizeof *l->items;
		for (k = 0; k < l->count; k++, n++) {
			nd[n].mm = &l->items[k];
			nd[n].v = (rc_memref_value_t *)&l->items[k].memref.value;
			nd[n].addr = NONE;
			nd[n].n = (uint8_t)bytes_of(nd[n].v->size);
			nd[n].plain = nd[n].v->size == RC_MEMSIZE_8_BITS || nd[n].v->size == RC_MEMSIZE_16_BITS || nd[n].v->size == RC_MEMSIZE_32_BITS;
			nd[n].reads = l->items[k].modifier_type == RC_OPERATOR_INDIRECT_READ;
		}
	}
	for (i = 1; i < n_ch; i++) {                   /* by address */
		chunk c = ch[i];
		for (k = i; k && ch[k - 1u].lo > c.lo; k--) ch[k] = ch[k - 1u];
		ch[k] = c;
	}
	for (pass = 0; pass < 2u; pass++) {            /* who is worked out from what: count, then fill */
		for (i = n_roots; i < nn; i++)
			for (k = 0; k < 2u; k++) {
				uint8_t kind;
				uint32_t j = operand_node(k ? &nd[i].mm->modifier : &nd[i].mm->parent, &kind);
				if (j == NONE) continue;
				if (j == NONE - 1u) return 0;
				if (pass) deps[nd[j].dep++] = i << 1 | (kind == RC_OPERAND_DELTA || kind == RC_OPERAND_PRIOR);
				else nd[j].dep++;
			}
		if (!pass) {
			for (i = 0, n = 0; i < nn; i++) n += nd[i].dep;
			GET(deps, n);
			starts(0);
		}
	}
	back(0);
	pass = 0; n_use = 0; all_users(game);
	GET(uses, n_use);
	for (i = 0, n = 0; i <= nn; i++) { k = nd[i].use; nd[i].use = n; n += k; }
	memset(seen, 0, nn * 8u);
	pass = 1; n_use = 0; all_users(game);
	back(1);
	free(seen); seen = 0;
	for (i = 0; i < nn; i++)                       /* the first update works out everything */
		if (nd[i].reads || nd[i].mm) todo[i >> 5] |= 1u << (i & 31u);
	ready = 1;
	return 1;
}

uint32_t gu_values(void) { return nn; }

/* ---- the pointers' plan for the recorder (ra_follow.h) ---- */
static struct { raf_area *a; uint16_t *of, *views, *next; uint8_t *kind; } P;
uint32_t gu_followed, gu_not_followed;

static uint32_t plan_node(uint32_t op, uint32_t a, uint32_t b, uint32_t k, uint32_t n)
{
	raf_node *x;
	if (P.a->nodes >= RAF_NODES) return RAF_NONE;
	x = &P.a->node[P.a->nodes];
	x->op = (uint8_t)op; x->a = (uint16_t)a; x->b = (uint16_t)b; x->k = k; x->n = (uint8_t)n; x->leaves = 0;
	return P.a->nodes++;
}

/* The plan's value for an operand (as rc_plain_operand has it). 0 = can't be followed;
 * *at = RAF_NONE: it is the constant *k. mask: only these bits of it. */
static int plan_operand(const rc_operand_t *op, uint32_t *at, uint32_t *k, uint32_t mask)
{
	static const struct { uint8_t shift, ok; uint32_t mask; } S[] = {
		[RC_MEMSIZE_8_BITS] = { 0, 1, 0xFF }, [RC_MEMSIZE_16_BITS] = { 0, 1, 0xFFFF },
		[RC_MEMSIZE_24_BITS] = { 0, 1, 0xFFFFFF }, [RC_MEMSIZE_32_BITS] = { 0, 1, 0xFFFFFFFF },
		[RC_MEMSIZE_LOW] = { 0, 1, 15 }, [RC_MEMSIZE_HIGH] = { 4, 1, 15 },
		[RC_MEMSIZE_BIT_0] = { 0, 1, 1 }, [RC_MEMSIZE_BIT_1] = { 1, 1, 1 }, [RC_MEMSIZE_BIT_2] = { 2, 1, 1 },
		[RC_MEMSIZE_BIT_3] = { 3, 1, 1 }, [RC_MEMSIZE_BIT_4] = { 4, 1, 1 }, [RC_MEMSIZE_BIT_5] = { 5, 1, 1 },
		[RC_MEMSIZE_BIT_6] = { 6, 1, 1 }, [RC_MEMSIZE_BIT_7] = { 7, 1, 1 },
		[RC_MEMSIZE_16_BITS_BE] = { 16, 2, 0xFFFFFFFF }, [RC_MEMSIZE_24_BITS_BE] = { 8, 2, 0xFFFFFFFF },
		[RC_MEMSIZE_32_BITS_BE] = { 0, 2, 0xFFFFFFFF }
	};
	uint32_t i, j, sz = op->size, v, type = op->type == RC_OPERAND_RECALL ? op->memref_access_type : op->type, old = type == RC_OPERAND_DELTA ? 1u : type == RC_OPERAND_PRIOR ? 2u : 0;
	*at = RAF_NONE; *k = 0;
	if (type == RC_OPERAND_CONST) { *k = op->value.num & mask; return 1; }
	if ((type != RC_OPERAND_ADDRESS && !old) || !op->value.memref) return 0;
	i = index_of(op->value.memref);
	if (i == NONE || P.of[i] == RAF_NONE || nd[i].v->type != RC_VALUE_TYPE_UNSIGNED || sz >= sizeof S / sizeof S[0] || !S[sz].ok) return 0;
	j = P.of[i];
	if (sz == RC_MEMSIZE_32_BITS && !old && !~mask) { *at = j; return 1; }
	for (v = P.views[j]; v != RAF_NONE; v = P.next[v])
		if (P.kind[v] == (sz | old << 6) && P.a->node[v].k == (S[sz].mask & mask)) { *at = v; return 1; }
	if (old && (j = plan_node(old == 1u ? RAF_PREV : RAF_PRIOR, j, RAF_NONE, 0, 0)) == RAF_NONE) return 0;
	v = plan_node(RAF_VIEW, j, S[sz].ok == 2, S[sz].mask & mask, S[sz].shift);
	if (v == RAF_NONE) return 0;
	j = P.of[i];
	P.kind[v] = (uint8_t)(sz | old << 6); P.next[v] = P.views[j]; P.views[j] = (uint16_t)v;
	*at = v;
	return 1;
}

typedef struct { uint32_t off; uint16_t at; uint8_t n; } leaf;
static int leaf_after(const leaf *a, const leaf *b) { return a->at != b->at ? a->at > b->at : a->off > b->off; }

int gu_follow(void *area)
{
	static const uint8_t ops[][2] = { { RC_OPERATOR_ADD, RAF_ADD }, { RC_OPERATOR_ADD_ACCUMULATOR, RAF_ADD }, { RC_OPERATOR_SUB, RAF_SUB },
		{ RC_OPERATOR_SUB_ACCUMULATOR, RAF_SUB }, { RC_OPERATOR_SUB_PARENT, RAF_RSUB }, { RC_OPERATOR_AND, RAF_AND },
		{ RC_OPERATOR_XOR, RAF_XOR }, { RC_OPERATOR_MULT, RAF_MUL },
		{ RC_OPERATOR_DIV, RAF_DIV }, { RC_OPERATOR_MOD, RAF_MOD } };
	uint32_t i, k, g, n = 0, last = RAF_NONE;
	uint8_t *input = 0;                            /* others are worked out from it */
	leaf *lf = 0;
	int ok = 0;
	memset(&P, 0, sizeof P);
	P.a = area;
	P.a->nodes = P.a->leaves = 0;
	gu_followed = gu_not_followed = 0;
	if (!ready) return 0;
	P.of = malloc(nn * 2u); P.views = malloc(RAF_NODES * 2u); P.next = malloc(RAF_NODES * 2u); P.kind = malloc(RAF_NODES);
	input = calloc(1, nn); lf = malloc(RAF_LEAVES * sizeof *lf);
	if (!P.of || !P.views || !P.next || !P.kind || !input || !lf) goto out;
	memset(P.of, 0xFF, nn * 2u); memset(P.views, 0xFF, RAF_NODES * 2u);
	for (i = nn; i-- > n_roots; )                  /* (what a value is made of comes before it) */
		if (nd[i].reads || input[i])
			for (k = 0; k < 2u; k++) {
				uint8_t kind;
				uint32_t j = operand_node(k ? &nd[i].mm->modifier : &nd[i].mm->parent, &kind);
				if (j < i) input[j] = 1;
			}
	for (i = 0; i < nn; i++) {
		uint32_t a, b, ka, kb;
		if (i < n_roots) {
			if (input[i] && nd[i].reads) P.of[i] = (uint16_t)plan_node(RAF_READ, RAF_NONE, RAF_NONE, nd[i].addr, nd[i].n);
			continue;
		}
		if (!nd[i].reads && !input[i]) continue;
		if (nd[i].mm->modifier_type == RC_OPERATOR_AND && nd[i].mm->modifier.type == RC_OPERAND_CONST) {
			if (nd[i].v->type == RC_VALUE_TYPE_UNSIGNED && plan_operand(&nd[i].mm->parent, &a, &ka, nd[i].mm->modifier.value.num) && a != RAF_NONE)
				P.of[i] = (uint16_t)a;     /* the usual mask of a pointer, in one step */
			continue;
		}
		if (!plan_operand(&nd[i].mm->parent, &a, &ka, ~0u) || !plan_operand(&nd[i].mm->modifier, &b, &kb, ~0u)) {
			gu_not_followed += nd[i].reads;
			continue;
		}
		if (a == RAF_NONE && b != RAF_NONE && nd[i].reads) { a = b; b = RAF_NONE; kb = ka; }   /* (a sum) */
		if (!nd[i].reads) {
			for (g = 0; g < sizeof ops / sizeof ops[0] && ops[g][0] != nd[i].mm->modifier_type; g++) ;
			if (g == sizeof ops / sizeof ops[0] || (a == RAF_NONE && b == RAF_NONE)) continue;
			if (nd[i].v->type != RC_VALUE_TYPE_UNSIGNED) continue;
			P.of[i] = (uint16_t)plan_node(ops[g][1], a, b, a == RAF_NONE ? ka : kb, 0);
			continue;
		}
		if (a == RAF_NONE) { a = plan_node(RAF_ADD, RAF_NONE, RAF_NONE, ka, 0); if (a == RAF_NONE) { gu_not_followed++; continue; } }
		if (input[i]) {                        /* a pointer from a pointer */
			P.of[i] = (uint16_t)plan_node(RAF_READ, a, b, kb, nd[i].n);
			if (P.of[i] == RAF_NONE) gu_not_followed++; else gu_followed++;
			continue;
		}
		if (b != RAF_NONE) { a = plan_node(RAF_ADD, a, b, 0, 0); kb = 0; }
		if (a == RAF_NONE || n >= RAF_LEAVES) { gu_not_followed++; continue; }
		lf[n].at = (uint16_t)a; lf[n].off = kb; lf[n++].n = nd[i].n;
		gu_followed++;
	}
	for (g = n / 2u; g; g /= 2u)                   /* by pointer, then by address */
		for (i = g; i < n; i++) {
			leaf x = lf[i];
			for (k = i; k >= g && leaf_after(&lf[k - g], &x); k -= g) lf[k] = lf[k - g];
			lf[k] = x;
		}
	for (i = 0, k = 0; i < n; i++) {               /* ranges that touch become one */
		if (k && lf[i].at == last && lf[i].off - P.a->off[k - 1u] <= P.a->len[k - 1u] &&
		    lf[i].off - P.a->off[k - 1u] + lf[i].n <= RAF_RUN) {
			uint32_t e = lf[i].off - P.a->off[k - 1u] + lf[i].n;
			if (e > P.a->len[k - 1u]) P.a->len[k - 1u] = (uint8_t)e;
			continue;
		}
		last = lf[i].at;
		P.a->off[k] = lf[i].off; P.a->len[k++] = lf[i].n;
		P.a->node[last].leaves++;
	}
	P.a->leaves = k;
	ok = 1;
out:
	free(P.of); free(P.views); free(P.next); free(P.kind); free(input); free(lf);
	return ok;
}

#ifdef GC_CHECK
/* after an update: is every value what rcheevos' full pass would have made it? */
uint32_t gu_wrong, gu_wrong_at, gu_compared;
void gu_verify(void)
{
	static uint32_t *old; static int have_old;
	uint32_t i;
	if (!old && !(old = malloc(nn * 4u + 4u))) return;
	for (i = 0; i < nn; i++) {
		const rc_memref_value_t *v = nd[i].v;
		uint32_t nv = v->value;
		if (nd[i].mm) nv = rc_get_modified_memref_value(nd[i].mm, peek, 0);
		else if (nd[i].reads) nv = rc_peek_value(nd[i].addr, v->size, peek, 0);
		gu_compared++;
		if (nv != v->value || (have_old && (v->changed != 0) != (old[i] != v->value)) ||
		    (have_old && v->changed && v->prior != old[i])) { gu_wrong++; gu_wrong_at = i; }
		old[i] = v->value;
	}
	have_old = 1;
}
/* and is a user marked exactly when something it reads changed? */
uint32_t gu_mark_wrong;
void gu_verify_marks(void)
{
	uint32_t i, d, u = 0;
	static uint8_t *want; static uint32_t nu;
	if (!want) { for (i = 0; i < nd[nn].use; i++) if (uses[i] >> 1 >= nu) nu = (uses[i] >> 1) + 1u; want = malloc(nu + 1u); if (!want) return; }
	memset(want, 0, nu);
	for (i = 0; i < nn; i++) if (nd[i].v->changed) for (d = nd[i].use; d < nd[i + 1u].use; d++) want[uses[d] >> 1] = 1;
	for (; u < nu; u++) if (use_mark[u] && (*use_mark[u] == g_rc_mark) != want[u]) gu_mark_wrong++;
}
/* everything the evaluations leave behind: hit counts, states, measured and submitted values */
static uint32_t hs;
static void h32(uint32_t v) { hs = (hs ^ v) * 16777619u; hs ^= hs >> 15; }
uint32_t gu_dump[8192], gu_ndump, gu_dump_of;       /* one achievement's (or leaderboard's) counters, for a look */
static uint32_t h_user, hs_all;
/* A count without a target is only ever read when AddHits or SubHits hands it on. */
static void hash_set(const rc_condset_t *cs)
{
	const rc_condition_t *c;
	for (c = cs->conditions; c; c = c->next) {
		int read = c->required_hits || c->type == RC_CONDITION_ADD_HITS || c->type == RC_CONDITION_SUB_HITS;
		hs_all = (hs_all ^ c->current_hits) * 16777619u;
		if (read) h32(c->current_hits);
		if (h_user == gu_dump_of && gu_ndump + 4u < 8192u) {
			gu_dump[gu_ndump++] = c->type; gu_dump[gu_ndump++] = c->required_hits; gu_dump[gu_ndump++] = c->current_hits; gu_dump[gu_ndump++] = (uint32_t)read;
		}
	}
}
uint32_t gu_each[4096], gu_nusers;                    /* a hash per achievement, then per leaderboard */
static void hash_trigger(const rc_trigger_t *t)
{
	const rc_condset_t *cs;
	h32(t->state); h32(t->measured_value);
	if (t->requirement) hash_set(t->requirement);
	for (cs = t->alternative; cs; cs = cs->next) hash_set(cs);
}
uint32_t gu_state_hash(rc_client_t *client)
{
	rc_client_subset_info_t *s;
	const rc_condset_t *cs;
	uint32_t k;
	uint32_t all = 0, u = 0;
	gu_ndump = 0;
	for (s = client->game->subsets; s; s = s->next) {
		for (k = 0; k < s->public_.num_achievements; k++, u++) {
			hs = 2166136261u; h_user = u;
			if (s->achievements[k].trigger && s->achievements[k].public_.state == RC_CLIENT_ACHIEVEMENT_STATE_ACTIVE) hash_trigger(s->achievements[k].trigger);
			if (u < 4096u) gu_each[u] = hs;
			all = (all ^ hs) * 16777619u;
		}
		for (k = 0; k < s->public_.num_leaderboards; k++, u++) {
			const rc_lboard_t *l = s->leaderboards[k].lboard;
			hs = 2166136261u; h_user = u;
			if (!l) continue;
			h32(l->state); h32((uint32_t)s->leaderboards[k].value);
			hash_trigger(&l->start); hash_trigger(&l->submit); hash_trigger(&l->cancel);
			if (l->state == RC_LBOARD_STATE_STARTED) for (cs = l->value.conditions; cs; cs = cs->next) hash_set(cs);
			if (u < 4096u) gu_each[u] = hs;
			all = (all ^ hs) * 16777619u;
		}
	}
	gu_nusers = u;
	return all;
}
#endif
