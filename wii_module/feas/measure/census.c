/* After a game loads: where does rcheevos' memory go? Counts the parsed
 * achievement logic (condition sets, conditions, pointer-chain steps) and the
 * game's shared memory references. Only the measuring build uses this. */
#include <stdio.h>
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
      h = mix(h, t->state); h = mix(h, t->measured_value); h = mix(h, t->has_hits);
      for (cs = t->requirement; cs; cs = (cs == t->requirement ? t->alternative : cs->next)) {
        rc_condition_t* c;
        h = mix(h, cs->is_paused);
        for (c = cs->conditions; c; c = c->next) {
          if (c->type == RC_CONDITION_ADD_ADDRESS || c->type == RC_CONDITION_ADD_SOURCE ||
              c->type == RC_CONDITION_SUB_SOURCE)
            continue;                    /* only the old build keeps these */
          h = mix(h, c->current_hits); h = mix(h, c->is_true);
        }
        if (cs == t->requirement && !t->alternative) break;
      }
    }
  }
  return h;
}
