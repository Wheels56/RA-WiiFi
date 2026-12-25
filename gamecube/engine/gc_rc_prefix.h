/* forced into rcheevos and the engine: what the Wii-only module's wo_rc_prefix.h does,
 * but game memory comes from the recorded frames (gc_mem.h), not from the console's RAM.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
int64_t esp_timer_get_time(void);
#include "gc_mem.h"
#define RC_INLINE_PEEK(addr, n) gc_peek((addr), (n))
#include <time.h>
#undef CLOCKS_PER_SEC          /* (newlib says 100: rcheevos would divide by 0) */
#define CLOCKS_PER_SEC 1000
