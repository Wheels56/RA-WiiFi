/* After a game loads: where does rcheevos' memory go? Counts the parsed
 * achievement logic (condition sets, conditions, pointer-chain steps) and the
 * game's shared memory references. Only the measuring build uses this. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "rc_client_internal.h"
#include "rc_internal.h"

void census(rc_client_t* client)
{
  rc_client_game_info_t* g = client->game;
  rc_client_subset_info_t* s;
  unsigned long sets = 0, conds = 0, ind = 0, ach = 0;
  if (!g) return;
  for (s = g->subsets; s; s = s->next) {
    uint32_t i;
    for (i = 0; i < s->public_.num_achievements; i++) {
      rc_trigger_t* t = s->achievements[i].trigger;
      rc_condset_t* cs;
      if (!t) continue;
      ach++;
      for (cs = t->requirement; cs; cs = (cs == t->requirement ? t->alternative : cs->next)) {
        sets++;
        conds += cs->num_pause_conditions + cs->num_reset_conditions + cs->num_hittarget_conditions +
                 cs->num_measured_conditions + cs->num_other_conditions;
        ind += cs->num_indirect_conditions;
        if (cs == t->requirement && !t->alternative) break;
      }
    }
  }
  printf("    census: %lu achievements, %lu condition sets (%u B each), %lu conditions + %lu pointer steps (%u B each)\n",
         ach, sets, (unsigned)sizeof(rc_condset_t), conds, ind, (unsigned)sizeof(rc_condition_t));
  printf("            memory refs %u (%u B each), derived refs %u (%u B each)\n",
         rc_memrefs_count_memrefs(g->runtime.memrefs), (unsigned)sizeof(rc_memref_t),
         rc_memrefs_count_modified_memrefs(g->runtime.memrefs), (unsigned)sizeof(rc_modified_memref_t));
  {
    rc_buffer_chunk_t* ch; size_t tot = 0, used = 0; unsigned n = 0;
    for (ch = g->buffer.chunk.next; ch; ch = ch->next) { tot += (size_t)(ch->end - ch->start); used += (size_t)(ch->write - ch->start); n++; }
    printf("            game buffer: %u chunks, %lu KB, %lu KB used\n", n, (unsigned long)(tot / 1024), (unsigned long)(used / 1024));
  }
  printf("            => sets %lu KB, conditions %lu KB, refs %lu KB\n", sets * sizeof(rc_condset_t) / 1024,
         (conds + ind) * sizeof(rc_condition_t) / 1024,
         (rc_memrefs_count_memrefs(g->runtime.memrefs) * sizeof(rc_memref_t) +
          rc_memrefs_count_modified_memrefs(g->runtime.memrefs) * sizeof(rc_modified_memref_t)) / 1024);
}

/* A fingerprint of all evaluation state after a frame: each achievement's trigger
 * state and measured value, and every stored (evaluated) condition's hits and
 * truth. Builds that keep or drop the pointer-step records must agree exactly. */
static uint32_t mix(uint32_t h, uint32_t v) { h ^= v; h *= 16777619u; return h; }

uint32_t digest(rc_client_t* client)
{
  rc_client_game_info_t* g = client->game;
  rc_client_subset_info_t* s;
  uint32_t h = 2166136261u;
  if (!g) return 0;
  for (s = g->subsets; s; s = s->next) {
    uint32_t i;
    for (i = 0; i < s->public_.num_achievements; i++) {
      rc_client_achievement_info_t* a = &s->achievements[i];
      rc_trigger_t* t = a->trigger;
      rc_condset_t* cs;
      h = mix(h, a->public_.id); h = mix(h, a->public_.state); h = mix(h, a->public_.unlocked);
      if (!t) continue;
      h = mix(h, t->state); h = mix(h, t->measured_value);
      if (!getenv("MEASURE_NOTRUTH")) h = mix(h, t->has_hits);   /* (only feeds the ignored RESET notice) */
      if (getenv("MEASURE_ACHLOG")) {
        rc_condset_t* q; rc_condition_t* k; unsigned ci = 0;
        printf("A %u st %u ms %u hh %u |", a->public_.id, t->state, t->measured_value, t->has_hits);
        for (q = t->requirement; q; q = (q == t->requirement ? t->alternative : q->next)) {
          for (k = q->conditions; k; k = k->next, ci++) if (k->required_hits) printf(" c%u=%u", ci, k->current_hits);
          printf(" /");
          if (q == t->requirement && !t->alternative) break;
        }
        printf("\n");
      }
      for (cs = t->requirement; cs; cs = (cs == t->requirement ? t->alternative : cs->next)) {
        rc_condition_t* c;
        h = mix(h, cs->is_paused);
        for (c = cs->conditions; c; c = c->next) {
          if (c->type == RC_CONDITION_ADD_ADDRESS || c->type == RC_CONDITION_ADD_SOURCE ||
              c->type == RC_CONDITION_SUB_SOURCE)
            continue;                    /* only the old build keeps these */
          if (!getenv("MEASURE_NOTRUTH") || c->required_hits) h = mix(h, c->current_hits);   /* (untargeted hits: display only) */
          if (!getenv("MEASURE_NOTRUTH")) h = mix(h, c->is_true);   /* (short-circuit leaves some unevaluated) */
        }
        if (cs == t->requirement && !t->alternative) break;
      }
    }
    for (i = 0; i < s->public_.num_leaderboards; i++) {   /* leaderboards: state, value, trigger states */
      rc_client_leaderboard_info_t* lb = &s->leaderboards[i];
      h = mix(h, lb->public_.id); h = mix(h, lb->public_.state); h = mix(h, lb->value_djb2);
      if (!lb->lboard) continue;
      h = mix(h, lb->lboard->state); h = mix(h, (uint32_t)lb->value);
      if (!getenv("MEASURE_NOTRUTH")) {   /* (nothing reads these; RC_COND_SKIP leaves unneeded ones as they were) */
        h = mix(h, lb->lboard->start.state); h = mix(h, lb->lboard->submit.state); h = mix(h, lb->lboard->cancel.state);
      }
      if (!getenv("MEASURE_NOTRUTH")) { h = mix(h, lb->lboard->start.has_hits); h = mix(h, lb->lboard->submit.has_hits); h = mix(h, lb->lboard->cancel.has_hits); }
    }
  }
  return h;
}

/* lbshape: a hash of every leaderboard's parsed logic (condition types, operators,
 * hit targets, operands, addresses, pointer chains), to compare two ways of
 * parsing them. MEASURE_LBSHAPE prints it after each load. */
static uint32_t mixs(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static uint32_t op_shape(uint32_t h, const rc_operand_t* op, int depth)
{
  h = mixs(h, op->type); h = mixs(h, op->size);
  /* (evaluation reads memref_access_type only for recall operands, and is_combining
   * only on a condition's own operands, not inside a shared memref) */
  if (op->type == RC_OPERAND_RECALL) h = mixs(h, op->memref_access_type);
  if (depth == 0) h = mixs(h, op->is_combining);
  if (op->type == RC_OPERAND_CONST) return mixs(h, op->value.num);
  if (op->type == RC_OPERAND_FP) { uint32_t w[2] = {0, 0}; memcpy(w, &op->value.dbl, sizeof op->value.dbl < 8 ? sizeof op->value.dbl : 8); return mixs(mixs(h, w[0]), w[1]); }
  if (rc_operand_is_memref(op) && op->value.memref && depth < 16) {
    const rc_memref_t* m = op->value.memref;
    /* (a modified memref's address is only a hash hint: with a {recall} modifier it holds pointer bits) */
    if (m->value.memref_type != RC_MEMREF_TYPE_MODIFIED_MEMREF) h = mixs(h, m->address);
    h = mixs(h, m->value.size); h = mixs(h, m->value.memref_type);
    if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
      const rc_modified_memref_t* mm = (const rc_modified_memref_t*)m;
      h = mixs(h, mm->modifier_type);
      h = op_shape(h, &mm->parent, depth + 1);
      h = op_shape(h, &mm->modifier, depth + 1);
    }
  }
  return h;
}
static uint32_t set_shape(uint32_t h, const rc_condset_t* cs)
{
  const rc_condition_t* c;
  for (; cs; cs = cs->next) {
    h = mixs(h, 0xC5);
    for (c = cs->conditions; c; c = c->next) {
      h = mixs(h, c->type); h = mixs(h, c->oper); h = mixs(h, c->required_hits);
      h = op_shape(h, &c->operand1, 0);
      if (c->oper != RC_OPERATOR_NONE) h = op_shape(h, &c->operand2, 0);   /* (no comparison: operand2 unset) */
    }
  }
  return h;
}
static uint32_t trig_shape(uint32_t h, const rc_trigger_t* t)
{
  h = set_shape(h, t->requirement);
  h = mixs(h, 0xA1);
  return set_shape(h, t->alternative);
}
uint32_t lbshape(rc_client_t* client, unsigned* n)
{
  rc_client_subset_info_t* s;
  uint32_t h = 2166136261u;
  *n = 0;
  if (!client->game) return 0;
  for (s = client->game->subsets; s; s = s->next) {
    uint32_t i;
    for (i = 0; i < s->public_.num_leaderboards; i++) {
      const rc_client_leaderboard_info_t* lb = &s->leaderboards[i];
      h = mixs(h, lb->public_.id); h = mixs(h, lb->value_djb2); h = mixs(h, lb->public_.state);
      if (!lb->lboard) continue;
      (*n)++;
      h = trig_shape(h, &lb->lboard->start); h = trig_shape(h, &lb->lboard->submit); h = trig_shape(h, &lb->lboard->cancel);
      h = set_shape(h, lb->lboard->value.conditions);
      if (getenv("MEASURE_LBSHAPE")[0] == '2') {
        printf("\n  lb %u: start %08x submit %08x cancel %08x value %08x", lb->public_.id,
               trig_shape(1, &lb->lboard->start), trig_shape(1, &lb->lboard->submit), trig_shape(1, &lb->lboard->cancel),
               set_shape(1, lb->lboard->value.conditions));
      }
    }
  }
  return h;
}

static void op_dump(const rc_operand_t* op, int depth)
{
  printf("%s(t%u s%u", depth ? "" : " ", op->type, op->size);
  if (op->type == RC_OPERAND_RECALL) printf(" acc%u mr%p", op->memref_access_type, (void*)op->value.memref);
  if (op->type == RC_OPERAND_CONST) printf(" #%u", op->value.num);
  else if (rc_operand_is_memref(op) && op->value.memref && depth < 16) {
    const rc_memref_t* m = op->value.memref;
    printf(" @%x s%u", m->address, m->value.size);
    if (m->value.memref_type == RC_MEMREF_TYPE_MODIFIED_MEMREF) {
      const rc_modified_memref_t* mm = (const rc_modified_memref_t*)m;
      printf(" op%u[", mm->modifier_type); op_dump(&mm->parent, depth + 1); printf(","); op_dump(&mm->modifier, depth + 1); printf("]");
    }
  }
  printf(")");
}
void lbdump(rc_client_t* client, unsigned id)
{
  rc_client_subset_info_t* s;
  for (s = client->game->subsets; s; s = s->next) {
    uint32_t i;
    for (i = 0; i < s->public_.num_leaderboards; i++) {
      const rc_client_leaderboard_info_t* lb = &s->leaderboards[i];
      const rc_condset_t* cs; const rc_condition_t* c; int part;
      if (lb->public_.id != id || !lb->lboard) continue;
      for (part = 0; part < 2; part++) {
        const rc_trigger_t* t = part ? &lb->lboard->submit : &lb->lboard->start;
        printf("%s\n", part ? "SUBMIT" : "START");
        int k;
        for (k = 0; k < 2; k++)
        for (cs = k ? t->alternative : t->requirement; cs; cs = k ? cs->next : 0) {
          printf(" set\n");
          for (c = cs->conditions; c; c = c->next) { printf("  c%u o%u h%u", c->type, c->oper, c->required_hits); op_dump(&c->operand1, 0); op_dump(&c->operand2, 0); printf("\n"); }
        }
      }
    }
  }
}
