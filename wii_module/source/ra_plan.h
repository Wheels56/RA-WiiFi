/*
 * ra_plan.h - the read plan: every memory read of the game's achievements, pointers included, as one
 * table that the Wii walks once per frame. Shared by the module (main.c) and the PC app
 * (pc_app/native/wiira_plan.c), so both sides follow it with the same code.
 *
 * The table lists nodes in an order where each one only needs earlier ones (RP_PREV excepted). The Wii
 * reads the memory and sends the bytes that changed; the PC walks the same table over those bytes, which
 * tells it the address each value came from. Nothing has to be asked for when a pointer moves.
 *
 * All the arithmetic is what rcheevos does for unsigned and signed 32-bit values (memref.c,
 * rc_get_modified_memref_value). A game with anything else in a pointer (floats, BCD) gets no plan.
 *
 * No switch statements: this module's build must not produce jump tables.
 */
#ifndef RA_PLAN_H
#define RA_PLAN_H

#define RP_NONE      0xFFFFu
/* op, bits 0-4 */
#define RP_CONST     0u    /* operand */
#define RP_READ      1u    /* memory at parent + operand; bits 5-6 = bytes - 1. No parent: at operand */
#define RP_PREV      2u    /* the parent's value one frame ago (placed before the parent) */
#define RP_PRIOR     3u    /* the parent's last different value; operand = its RP_PREV node */
#define RP_AND       4u
#define RP_ADD       5u
#define RP_SUB       6u
#define RP_MUL       7u
#define RP_DIV       8u
#define RP_XOR       9u
#define RP_MOD       10u
#define RP_RSUB      11u   /* operand - parent */
#define RP_OPS       12u
#define RP_OP(op)    ((op) & 0x1Fu)
#define RP_WIDTH(op) ((((op) >> 5) & 3u) + 1u)
#define RP_NODE_ARG  0x20u /* arithmetic: operand = another node (low 16 bits) and its size (bits 16-23) */
/* size, bits 0-4: rcheevos' RC_MEMSIZE_*, applied to the parent's value. Bit 7: then & 0x1FFFFFFF */
#define RP_SIZE(s)   ((s) & 0x1Fu)
#define RP_MASK      0x80u

typedef struct {
	unsigned int   operand;
	unsigned short parent;
	unsigned char  op;
	unsigned char  size;
} rp_node_t;                  /* 8 bytes, big-endian on the wire */

/* rc_transform_memref_value for the whole-number sizes; v = the bytes, lowest address first in bits 0-7 */
static unsigned int rp_xform(unsigned int v, unsigned int s)
{
	if (s == 3)  return v;
	if (s == 17) return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
	if (s == 0)  return v & 0xFFu;
	if (s == 1)  return v & 0xFFFFu;
	if (s == 2)  return v & 0xFFFFFFu;
	if (s == 15) return ((v >> 8) & 0xFFu) | ((v & 0xFFu) << 8);
	if (s == 16) return ((v >> 16) & 0xFFu) | (v & 0xFF00u) | ((v & 0xFFu) << 16);
	if (s == 4)  return v & 0xFu;
	if (s == 5)  return (v >> 4) & 0xFu;
	return (v >> (s - 6)) & 1u;   /* 6-13: one bit */
}
#define RP_SIZE_OK(s) ((s) <= 13u || ((s) >= 15u && (s) <= 17u))

static unsigned int rp_edge(const rp_node_t *n, const unsigned int *val)
{
	unsigned int v = rp_xform(val[n->parent], RP_SIZE(n->size));
	return (n->size & RP_MASK) ? v & 0x1FFFFFFFu : v;
}

/* Everything but RP_READ. The divisions are the caller's (this ARM has no divide instruction). */
static unsigned int rp_calc(unsigned int i, const rp_node_t *n, const unsigned int *val)
{
	unsigned int op = RP_OP(n->op), a, b = n->operand;
	if (op == RP_CONST) return b;
	if (op == RP_PREV)  return val[n->parent];
	if (op == RP_PRIOR) return val[n->parent] != val[b] ? val[b] : val[i];
	a = rp_edge(n, val);
	if (n->op & RP_NODE_ARG)
		b = rp_xform(val[b & 0xFFFFu], RP_SIZE(b >> 16));
	if (op == RP_AND)  return a & b;
	if (op == RP_ADD)  return a + b;
	if (op == RP_SUB)  return a - b;
	if (op == RP_MUL)  return a * b;
	if (op == RP_XOR)  return a ^ b;
	if (op == RP_RSUB) return b - a;
	if (op == RP_DIV)  return b ? a / b : 0;
	return b ? a % b : 0;
}

/* Is node i safe to walk in a table of n? */
static int rp_node_ok(const rp_node_t *p, unsigned int i, unsigned int n)
{
	const rp_node_t *d = p + i;
	unsigned int op = RP_OP(d->op);
	if (op >= RP_OPS || !RP_SIZE_OK(RP_SIZE(d->size))) return 0;
	if (op == RP_CONST) return 1;
	if (op == RP_READ && d->parent == RP_NONE) return 1;
	if (op == RP_PREV) return d->parent < n;
	if (d->parent >= i) return 0;
	if (op == RP_PRIOR) return d->operand < i;
	if (op != RP_READ && (d->op & RP_NODE_ARG))
		return (d->operand & 0xFFFFu) < i && RP_SIZE_OK(RP_SIZE(d->operand >> 16));
	return 1;
}

/* A frame's record: for each value that changed, how many shipped nodes were skipped since the last one
 * (255 = 255 skipped and more to come), then its bytes. Shipped: every RP_READ (its own width), and in a
 * full record, which counts from zero, also RP_PREV and RP_PRIOR (4 bytes). */
#define RP_SHIPS(op, full) (RP_OP(op) == RP_READ || ((full) && (RP_OP(op) == RP_PREV || RP_OP(op) == RP_PRIOR)))
#define RP_SHIP_WIDTH(op)  (RP_OP(op) == RP_READ ? RP_WIDTH(op) : 4u)

#endif
