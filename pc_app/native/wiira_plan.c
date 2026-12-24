/*
 * wiira_plan.c - builds the read plan (wii_module/source/ra_plan.h) from the loaded game's achievements
 * and, for each frame the Wii records, puts the bytes it sent at the addresses they were read from.
 */
#include <stdlib.h>
#include <string.h>

#include "rc_client.h"
#include "rc_client_internal.h"
#include "rcheevos/rc_internal.h"
#include "../../wii_module/source/ra_plan.h"

#define EXPORT __declspec(dllexport)
#define CAP 0xFFF0u
#define HASH (1u << 18)

void wiira_frame_begin(void);                                    /* wiira_shim.c */
void wiira_frame_put(uint32_t address, uint32_t value, uint32_t width);
int wiira_frame_get(uint32_t address, uint32_t width, uint32_t* value);
void wiira_stray_on(int on);

static rp_node_t *g_n;          /* the plan */
static uint32_t *g_val;         /* its values, as on the Wii */
static uint32_t *g_seen_val;    /* its values, as rcheevos will see them (whole) */
static uint32_t g_torn[2];      /* the last frame that wasn't whole: the address that is missing, the node */
static uint32_t g_count, g_history;
static int g_full_ready;

/* ---- building ------------------------------------------------------------------------------- */
typedef struct { const void* key; int32_t node; } slot_t;
static slot_t* g_seen;          /* memref -> node */
static int32_t* g_same;         /* node contents -> node */
static const char* g_why;       /* why there's no plan */
static uint32_t g_front;        /* RP_PREV nodes, all at the start */
static int g_pass;

static uint32_t mix(uint64_t x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; return (uint32_t)x & (HASH - 1); }

static int32_t no(const char* why) { if (!g_why) g_why = why; return -1; }

static int32_t push(uint32_t operand, uint32_t parent, uint32_t op, uint32_t size)
{
  /* reads of the same place in different widths are one node, as wide as the widest */
  uint32_t kind = RP_OP(op) == RP_READ ? RP_READ : op;
  uint32_t h = mix(((uint64_t)operand << 32 ^ ((uint64_t)parent << 16)) ^ (kind << 8) ^ size), i;
  for (; g_same[h] >= 0; h = (h + 1) & (HASH - 1)) {
    rp_node_t* n = &g_n[g_same[h]];
    if (n->operand == operand && n->parent == parent && n->size == size &&
        (RP_OP(n->op) == RP_READ ? RP_READ : n->op) == kind) {
      if (kind == RP_READ && RP_WIDTH(op) > RP_WIDTH(n->op))
        n->op = (uint8_t)op;
      return g_same[h];
    }
  }
  if (g_count >= CAP)
    return no("too many reads");
  i = g_count++;
  g_n[i].operand = operand;
  g_n[i].parent = (uint16_t)parent;
  g_n[i].op = (uint8_t)op;
  g_n[i].size = (uint8_t)size;
  g_same[h] = (int32_t)i;
  return (int32_t)i;
}

static uint32_t width_of(uint8_t size)
{
  switch (rc_memref_shared_size(size)) {
    case RC_MEMSIZE_8_BITS: return 1;
    case RC_MEMSIZE_16_BITS: return 2;
    case RC_MEMSIZE_24_BITS: return 3;
    default: return 4;
  }
}

static int32_t memref_node(const rc_memref_t* m, int depth);

/* An operand of a pointer calculation: its node and the size to read it with. */
static int32_t operand_node(const rc_operand_t* o, uint32_t* size, int* is_signed, int depth)
{
  uint8_t type = o->type;
  const rc_memref_t* m;
  int32_t node, prev;
  *is_signed = 0;
  *size = RC_MEMSIZE_32_BITS;
  if (type == RC_OPERAND_RECALL) {
    type = o->memref_access_type;
    if (rc_operand_type_is_memref(type) && !o->value.memref)
      return push(0, RP_NONE, RP_CONST, 0);
  }
  if (type == RC_OPERAND_CONST)
    return push(o->value.num, RP_NONE, RP_CONST, 0);
  if (type != RC_OPERAND_ADDRESS && type != RC_OPERAND_DELTA && type != RC_OPERAND_PRIOR && type != RC_OPERAND_INVERTED)
    return no("a float or BCD value in a pointer");
  m = o->value.memref;
  if (m->value.type == RC_VALUE_TYPE_FLOAT)
    return no("a float in a pointer");
  *is_signed = m->value.type == RC_VALUE_TYPE_SIGNED;
  node = memref_node(m, depth + 1);
  if (node < 0)
    return -1;
  if (!RP_SIZE_OK(o->size))
    return no("an unusual size in a pointer");
  *size = o->size;
  /* the node may be wider than this memref: read only the memref's own bytes */
  if (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF ||
      ((const rc_modified_memref_t*)m)->modifier_type == RC_OPERATOR_INDIRECT_READ) {
    if (width_of(o->size) > width_of(m->value.size)) {
      if (o->size != RC_MEMSIZE_16_BITS && o->size != RC_MEMSIZE_24_BITS && o->size != RC_MEMSIZE_32_BITS)
        return no("a value read wider than its memory");
      *size = m->value.size;
    }
    if (rc_memref_shared_size(m->value.size) != m->value.size && m->value.size != o->size)
      return no("a part of a byte read as another size");
  }
  if (type == RC_OPERAND_ADDRESS)
    return node;
  if (type == RC_OPERAND_INVERTED) {
    uint32_t mask;
    if (*is_signed || o->size == RC_MEMSIZE_BITCOUNT)
      return no("an unusual inverted value in a pointer");
    mask = o->size >= RC_MEMSIZE_BIT_0 && o->size <= RC_MEMSIZE_BIT_7 ? 1 : rp_xform(0xFFFFFFFFu, o->size);
    node = push(mask, (uint32_t)node, RP_XOR, *size);
    *size = RC_MEMSIZE_32_BITS;
    return node;
  }
  if (type == RC_OPERAND_PRIOR && m->value.size != RC_MEMSIZE_32_BITS) {
    /* the last different value of just these bytes: the node may be wider */
    node = push(0xFFFFFFFFu, (uint32_t)node, RP_AND, rc_memref_shared_size(m->value.size));
    if (node < 0)
      return -1;
  }
  /* one frame ago: a node at the start of the table, before its parent (see plan_build's passes) */
  ++g_history;
  if (g_pass == 0) {
    g_front++;
    return node;
  }
  for (prev = 0; prev < (int32_t)g_front; prev++) {
    if (g_n[prev].parent == node || g_n[prev].parent == RP_NONE)
      break;
  }
  if (prev == (int32_t)g_front)
    return no("history table full");
  g_n[prev].parent = (uint16_t)node;
  return type == RC_OPERAND_DELTA ? prev : push((uint32_t)prev, (uint32_t)node, RP_PRIOR, 3);
}

static int32_t memref_node(const rc_memref_t* m, int depth)
{
  const rc_modified_memref_t* mm;
  uint32_t h, psize, msize, op, operand;
  int32_t parent, node, arg;
  int psigned, msigned;

  if (depth > 200)
    return no("pointers too deep");
  for (h = mix((uint64_t)(uintptr_t)m); g_seen[h].key; h = (h + 1) & (HASH - 1))
    if (g_seen[h].key == m)
      return g_seen[h].node;

  if (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) {
    node = push(m->address, RP_NONE, RP_READ | (width_of(m->value.size) - 1) << 5, 0);
  }
  else {
    mm = (const rc_modified_memref_t*)m;
    parent = operand_node(&mm->parent, &psize, &psigned, depth);
    if (parent < 0)
      return -1;
    if (mm->modifier_type == RC_OPERATOR_INDIRECT_READ) {
      if (mm->modifier.type != RC_OPERAND_CONST)
        return no("a pointer's offset read from memory");
      operand = mm->modifier.value.num;
      op = RP_READ | (width_of(mm->memref.value.size) - 1) << 5;
      /* read(pointer & 0x1FFFFFFF): one node instead of two */
      if (psize == RC_MEMSIZE_32_BITS && g_n[parent].op == RP_AND && g_n[parent].operand == 0x1FFFFFFFu &&
          !(g_n[parent].size & RP_MASK)) {
        psize = g_n[parent].size | RP_MASK;
        parent = g_n[parent].parent;
      }
      node = push(operand, (uint32_t)parent, op, psize);
    }
    else {
      if (m->value.type == RC_VALUE_TYPE_FLOAT)
        return no("a float in a pointer");
      switch (mm->modifier_type) {
        case RC_OPERATOR_MULT: op = RP_MUL; break;
        case RC_OPERATOR_DIV: op = RP_DIV; break;
        case RC_OPERATOR_AND: op = RP_AND; break;
        case RC_OPERATOR_XOR: op = RP_XOR; break;
        case RC_OPERATOR_MOD: op = RP_MOD; break;
        case RC_OPERATOR_ADD: case RC_OPERATOR_ADD_ACCUMULATOR: op = RP_ADD; break;
        case RC_OPERATOR_SUB: case RC_OPERATOR_SUB_ACCUMULATOR: op = RP_SUB; break;
        case RC_OPERATOR_SUB_PARENT: op = RP_RSUB; break;
        default: return no("an unknown operation in a pointer");
      }
      msigned = 0;
      if (mm->modifier.type == RC_OPERAND_CONST) {
        operand = mm->modifier.value.num;
      }
      else {
        arg = operand_node(&mm->modifier, &msize, &msigned, depth);
        if (arg < 0)
          return -1;
        operand = (uint32_t)arg | msize << 16;
        op |= RP_NODE_ARG;
      }
      if ((psigned || msigned) && (RP_OP(op) == RP_DIV || RP_OP(op) == RP_MOD))
        return no("a signed division in a pointer");
      node = push(operand, (uint32_t)parent, op, psize);
    }
  }
  if (node < 0)
    return -1;
  for (h = mix((uint64_t)(uintptr_t)m); g_seen[h].key; h = (h + 1) & (HASH - 1)) {}
  g_seen[h].key = m;
  g_seen[h].node = node;
  return node;
}

/* ---- other versions of the game ----------------------------------------------------------------
 * Sets often list every condition once per region, each group with a check of the game ID in memory. On
 * this copy of the game the other regions' groups are false for good, so what they read doesn't matter:
 * the Wii needn't read it. A group is left out only if nothing in it can reach beyond the group. */
static uint8_t g_id[6];          /* the start of the Wii's memory */
static int g_id_known;
static uint32_t g_left_out;      /* values not read */
static slot_t* g_mark;           /* value -> 1: a group that can be true reads it, 0: only others do */

EXPORT void wiira_plan_game(const char* id6)
{
  g_id_known = id6 && strlen(id6) >= 6;
  if (g_id_known)
    memcpy(g_id, id6, 6);
}

EXPORT uint32_t wiira_plan_left_out(void) { return g_left_out; }

/* A plain check of the game ID that says "not this game"? For a PauseIf that is the check being true, for
   the others the check being false. */
static int id_differs(const rc_condition_t* c)
{
  const rc_operand_t *a = &c->operand1, *b = &c->operand2;
  const rc_memref_t* m;
  uint32_t i, w, v = 0, n;
  if (c->required_hits || a->type != RC_OPERAND_ADDRESS || b->type != RC_OPERAND_CONST || !RP_SIZE_OK(a->size))
    return 0;
  m = a->value.memref;
  if (m->value.memref_type != RC_MEMREF_TYPE_MEMREF || m->value.type != RC_VALUE_TYPE_UNSIGNED)
    return 0;
  w = width_of(a->size);
  if (w > width_of(m->value.size) || m->address > 6 || m->address + w > 6)
    return 0;
  for (i = 0; i < w; i++)
    v |= (uint32_t)g_id[m->address + i] << (8 * i);
  v = rp_xform(v, a->size);
  n = b->value.num;
  if (c->oper != RC_OPERATOR_EQ && c->oper != RC_OPERATOR_NE)
    return 0;
  i = (v == n) == (c->oper == RC_OPERATOR_EQ);   /* is the check true? */
  return c->type == RC_CONDITION_PAUSE_IF ? i : !i;
}

int wiira_group_is_dead(const rc_condset_t* set)
{
  const rc_condition_t* c;
  int dead = 0, chained = 0, measured = 0;
  if (!g_id_known)
    return 0;
  /* "PauseIf the game ID isn't ...", before any other PauseIf: the group is paused for good, and rcheevos
     looks at nothing else in it */
  for (c = set->conditions; c; c = c->next) {
    if (c->type == RC_CONDITION_PAUSE_IF) {
      if (!chained && id_differs(c))
        return 1;
      break;
    }
    chained = c->type == RC_CONDITION_ADD_SOURCE || c->type == RC_CONDITION_SUB_SOURCE ||
              c->type == RC_CONDITION_ADD_ADDRESS || c->type == RC_CONDITION_ADD_HITS ||
              c->type == RC_CONDITION_SUB_HITS || c->type == RC_CONDITION_AND_NEXT ||
              c->type == RC_CONDITION_OR_NEXT || c->type == RC_CONDITION_RESET_NEXT_IF;
  }
  chained = 0;
  for (c = set->conditions; c; c = c->next) {
    switch (c->type) {
      case RC_CONDITION_PAUSE_IF: case RC_CONDITION_RESET_IF:
        return 0;                  /* these reach the whole achievement */
      case RC_CONDITION_MEASURED:
        measured = 1;              /* progress counts even from a false group, unless a MeasuredIf is false */
        chained = 0;
        break;
      case RC_CONDITION_STANDARD:
        if (!chained && id_differs(c)) dead |= 1;
        chained = 0;
        break;
      case RC_CONDITION_MEASURED_IF:
        if (!chained && id_differs(c)) dead |= 2;
        chained = 0;
        break;
      case RC_CONDITION_TRIGGER:
        chained = 0;
        break;
      case RC_CONDITION_REMEMBER:
        break;
      default:
        chained = 1;               /* part of the condition that follows */
        break;
    }
  }
  return measured ? (dead & 2) != 0 : dead != 0;
}

static void mark(const rc_memref_t* m, int live, int depth);

static void mark_operand(const rc_operand_t* o, int live, int depth)
{
  uint8_t type = o->type == RC_OPERAND_RECALL ? o->memref_access_type : o->type;
  if (rc_operand_type_is_memref(type) && o->value.memref)
    mark(o->value.memref, live, depth + 1);
}

static void mark(const rc_memref_t* m, int live, int depth)
{
  uint32_t h;
  for (h = mix((uint64_t)(uintptr_t)m); g_mark[h].key; h = (h + 1) & (HASH - 1))
    if (g_mark[h].key == m) {
      if (g_mark[h].node >= live)
        return;
      break;
    }
  g_mark[h].key = m;
  g_mark[h].node = live;
  if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF && depth < 200) {
    mark_operand(&((const rc_modified_memref_t*)m)->parent, live, depth);
    mark_operand(&((const rc_modified_memref_t*)m)->modifier, live, depth);
  }
}

static void mark_groups(const rc_condset_t* set)
{
  const rc_condition_t* c;
  for (; set; set = set->next) {
    int live = !wiira_group_is_dead(set);
    for (c = set->conditions; c; c = c->next) {
      mark_operand(&c->operand1, live, 0);
      mark_operand(&c->operand2, live, 0);
    }
  }
}

static void mark_trigger(const rc_trigger_t* t)
{
  if (t) {
    mark_groups(t->requirement);
    mark_groups(t->alternative);
  }
}

static void mark_all(const rc_client_t* client)
{
  const rc_client_subset_info_t* s;
  const rc_richpresence_t* rp;
  const rc_richpresence_display_t* d;
  const rc_richpresence_display_part_t* p;
  const rc_value_t* v;
  uint32_t i;
  for (s = client->game->subsets; s; s = s->next) {
    for (i = 0; i < s->public_.num_achievements; i++)
      mark_trigger(s->achievements[i].trigger);
    for (i = 0; i < s->public_.num_leaderboards; i++) {
      const rc_lboard_t* b = s->leaderboards[i].lboard;
      if (b) {
        mark_trigger(&b->start);
        mark_trigger(&b->submit);
        mark_trigger(&b->cancel);
        mark_groups(b->value.conditions);
        for (v = b->progress; v; v = v->next)
          mark_groups(v->conditions);
      }
    }
  }
  rp = client->game->runtime.richpresence ? client->game->runtime.richpresence->richpresence : NULL;
  if (rp) {
    for (v = rp->values; v; v = v->next)
      mark_groups(v->conditions);
    for (d = rp->first_display; d; d = d->next) {
      mark_trigger(&d->trigger);
      for (p = d->display; p; p = p->next)
        mark_operand(&p->value, 1, 0);
    }
  }
}

/* Read only by groups that can't be true? (A value nobody seems to use is read, to be safe.) */
static int left_out(const rc_memref_t* m)
{
  uint32_t h;
  if (!g_id_known || (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF && m->address < 8))
    return 0;                      /* (the game ID itself is always read) */
  for (h = mix((uint64_t)(uintptr_t)m); g_mark[h].key; h = (h + 1) & (HASH - 1))
    if (g_mark[h].key == m) {
      if (g_mark[h].node)
        return 0;
      g_left_out++;
      return 1;
    }
  return 0;
}

static int walk_all(const rc_memrefs_t* memrefs)
{
  const rc_memref_list_t* l;
  const rc_modified_memref_list_t* ml;
  uint32_t i;
  for (l = &memrefs->memrefs; l; l = l->next)
    for (i = 0; i < l->count; i++)
      if (l->items[i].value.type != RC_VALUE_TYPE_NONE && !left_out(&l->items[i]) && memref_node(&l->items[i], 0) < 0)
        return 0;
  for (ml = &memrefs->modified_memrefs; ml; ml = ml->next)
    for (i = 0; i < ml->count; i++)
      if (ml->items[i].modifier_type == RC_OPERATOR_INDIRECT_READ && !left_out(&ml->items[i].memref) &&
          memref_node(&ml->items[i].memref, 0) < 0)
        return 0;
  return 1;
}

/* Drop nodes nothing uses any more (the "& 0x1FFFFFFF" steps that became part of a read). */
static void compact(void)
{
  uint8_t* used = (uint8_t*)calloc(g_count + 1, 1);
  uint16_t* to = (uint16_t*)calloc(g_count + 1, sizeof(uint16_t));
  uint32_t i, k = 0;
  for (i = g_count; i-- > 0;) {
    rp_node_t* n = &g_n[i];
    if (RP_OP(n->op) == RP_READ)
      used[i] = 1;
    if (!used[i])
      continue;
    if (RP_OP(n->op) == RP_PRIOR)
      used[n->operand] = 1;
    else if (RP_OP(n->op) != RP_READ && RP_OP(n->op) > RP_PRIOR && (n->op & RP_NODE_ARG))
      used[n->operand & 0xFFFF] = 1;
    if (RP_OP(n->op) != RP_PREV && n->parent != RP_NONE)
      used[n->parent] = 1;
  }
  /* (an RP_PREV's parent is always a calculation or read that stays: keep it and what it needs) */
  for (i = 0; i < g_front && i < g_count; i++) {
    uint32_t p = g_n[i].parent;
    if (!used[i] || p == RP_NONE)
      continue;
    while (!used[p]) {
      used[p] = 1;
      if (RP_OP(g_n[p].op) > RP_PRIOR && (g_n[p].op & RP_NODE_ARG))
        used[g_n[p].operand & 0xFFFF] = 1;
      if (g_n[p].parent == RP_NONE)
        break;
      p = g_n[p].parent;
    }
  }
  for (i = 0; i < g_count; i++)
    if (used[i])
      to[i] = (uint16_t)k++;
  for (i = 0; i < g_count; i++) {
    rp_node_t n = g_n[i];
    if (!used[i])
      continue;
    if (n.parent != RP_NONE)
      n.parent = to[n.parent];
    if (RP_OP(n.op) == RP_PRIOR)
      n.operand = to[n.operand];
    else if (RP_OP(n.op) > RP_PRIOR && (n.op & RP_NODE_ARG))
      n.operand = (n.operand & 0xFFFF0000u) | to[n.operand & 0xFFFF];
    g_n[to[i]] = n;
  }
  g_count = k;
  free(used);
  free(to);
}

/* Build the plan for the loaded game. Returns the number of nodes, 0 = none (wiira_plan_why). */
EXPORT uint32_t wiira_plan_build(rc_client_t* client)
{
  const rc_memrefs_t* memrefs = rc_client_get_memrefs(client);
  uint32_t i, front = 0;
  int ok = 0;
  g_count = 0;
  g_full_ready = 0;
  g_why = NULL;
  if (!memrefs)
    return 0;
  if (!g_n) {
    g_n = (rp_node_t*)calloc(CAP, sizeof(rp_node_t));
    g_val = (uint32_t*)calloc(CAP, sizeof(uint32_t));
    g_seen_val = (uint32_t*)calloc(CAP, sizeof(uint32_t));
  }
  g_seen = (slot_t*)malloc(HASH * sizeof(slot_t));
  g_same = (int32_t*)malloc(HASH * sizeof(int32_t));
  g_mark = (slot_t*)calloc(HASH, sizeof(slot_t));
  if (g_mark && g_id_known)
    mark_all(client);
  else
    g_id_known = 0;
  /* Pass 0 counts the "one frame ago" values; pass 1 has their nodes at the start of the table. */
  for (g_pass = 0; g_pass < 2 && g_n && g_val && g_seen_val && g_seen && g_same; g_pass++) {
    memset(g_seen, 0, HASH * sizeof(slot_t));
    memset(g_same, 0xFF, HASH * sizeof(int32_t));
    g_count = g_history = g_left_out = 0;
    if (g_pass == 0)
      g_front = 0;
    else {
      if (front >= CAP)
        break;
      g_front = front;
      for (i = 0; i < front; i++) {
        g_n[i].operand = 0;
        g_n[i].parent = RP_NONE;
        g_n[i].op = RP_PREV;
        g_n[i].size = 3;
      }
      g_count = front;
    }
    ok = walk_all(memrefs);
    front = g_front;
    if (!ok)
      break;
  }
  free(g_seen);
  free(g_same);
  free(g_mark);
  wiira_stray_on(g_left_out == 0);   /* (the values left out are still looked up, and don't count) */
  if (ok && g_pass == 2) {
    compact();
    for (i = 0; i < g_count; i++)
      if (!rp_node_ok(g_n, i, g_count)) {
        g_why = "the plan doesn't check out";
        ok = 0;
        break;
      }
  }
  if (!ok || g_pass != 2) {
    g_count = 0;
    return 0;
  }
  memset(g_val, 0, g_count * sizeof(uint32_t));
  memset(g_seen_val, 0, g_count * sizeof(uint32_t));
  return g_count;
}

EXPORT const char* wiira_plan_why(void) { return g_why ? g_why : ""; }
EXPORT uint32_t wiira_plan_history(void) { return g_history; }

/* Nodes first.. as they go to the Wii (8 bytes each, big-endian). */
EXPORT uint32_t wiira_plan_nodes(uint32_t first, uint32_t count, uint8_t* out)
{
  uint32_t i;
  for (i = 0; i < count && first + i < g_count; i++, out += 8) {
    const rp_node_t* n = &g_n[first + i];
    out[0] = (uint8_t)(n->operand >> 24); out[1] = (uint8_t)(n->operand >> 16);
    out[2] = (uint8_t)(n->operand >> 8);  out[3] = (uint8_t)n->operand;
    out[4] = (uint8_t)(n->parent >> 8);   out[5] = (uint8_t)n->parent;
    out[6] = n->op;                       out[7] = n->size;
  }
  return i;
}

/* ---- one frame from the Wii ------------------------------------------------------------------ */
/* Returns 1, or 0 if the record doesn't fit the plan (then only a full record helps). */
/* The game runs on while the Wii walks the plan. When it changes a pointer half-way, two reads of the same
 * place can differ, and rcheevos, which sees one value, may follow it to where the Wii didn't look. This
 * walks the way rcheevos will. 0: it would read something the frame didn't bring. */
static int whole(int full)
{
  uint32_t i, a;
  for (i = 0; i < g_count; i++) {
    const rp_node_t* n = &g_n[i];
    if (RP_OP(n->op) == RP_READ) {
      a = n->operand + (n->parent == RP_NONE ? 0 : rp_edge(n, g_seen_val));
      if (!wiira_frame_get(a, RP_WIDTH(n->op), &g_seen_val[i])) {
        g_torn[0] = a;
        g_torn[1] = i;
        return 0;
      }
    }
    else {
      g_seen_val[i] = full && RP_SHIPS(n->op, 1) ? g_val[i] : rp_calc(i, n, g_seen_val);
    }
  }
  return 1;
}

EXPORT void wiira_plan_torn(uint32_t* address, uint32_t* node)
{
  *address = g_torn[0];
  *node = g_torn[1];
}

/* 1: the frame can be checked. 2: it can't, the next one can. 0: a full record is needed. */
EXPORT int wiira_plan_apply(const uint8_t* rec, uint32_t len, int full)
{
  uint32_t i, k, w, v, off = 0, skip = 0;
  int have = 0;               /* skip = shipped nodes before the next changed one */
  if (full)
    g_full_ready = 1;
  if (!g_full_ready)
    return 0;
  wiira_frame_begin();
#define NEXT() do { have = 0; skip = 0; while (off < len) { uint8_t b = rec[off++]; skip += b; if (b != 255) { have = 1; break; } } } while (0)
  NEXT();
  for (i = 0; i < g_count; i++) {
    const rp_node_t* n = &g_n[i];
    if (RP_SHIPS(n->op, full)) {
      w = RP_SHIP_WIDTH(n->op);
      v = full ? 0 : g_val[i];
      if (have && skip-- == 0) {
        if (off + w > len)
          return g_full_ready = 0;
        for (v = 0, k = 0; k < w; k++)
          v |= (uint32_t)rec[off++] << (8 * k);
        NEXT();
      }
      g_val[i] = v;
      if (RP_OP(n->op) == RP_READ)
        wiira_frame_put(n->operand + (n->parent == RP_NONE ? 0 : rp_edge(n, g_val)), v, w);
    }
    else {
      g_val[i] = rp_calc(i, n, g_val);
    }
  }
  if (have || off != len)
    return g_full_ready = 0;
  return whole(full) ? 1 : 2;
}
