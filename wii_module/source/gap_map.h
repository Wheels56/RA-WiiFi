#ifndef GAP_MAP_H
#define GAP_MAP_H
#include "types.h"

/* Memory of the network processor's half that IOS56 and its modules leave unused, for the frame records.
 * Returns its start and size, or 0 when it can't be had (nothing is changed then). */
u8 *ra_gap_memory(u32 *size);
#endif
