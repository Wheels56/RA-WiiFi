#ifndef WO_MAP_H
#define WO_MAP_H
#include "types.h"

/* Map the IOS memory no module claims and hand it to the rcheevos heap (after
 * wo_heap_init). Block states (wo_map_state): 1 in use, 2 section has no page
 * table, 3 another access domain, 4 already mapped by someone (left alone),
 * 5 page table not where expected, 6 failed the read-back check. */
typedef struct {
	u32 err, ttbr, blocks, added, kb;
} wo_map_result;

void wo_map_add_to_heap(wo_map_result *r);
u32  wo_map_state(u32 i);
#endif
