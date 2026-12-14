/* PC test: route rcheevos' and the core's heap calls to wo_heap, with the
 * Wii's budget, so fragmentation and peaks match the module. */
#ifndef WO_PC_ALLOC_H
#define WO_PC_ALLOC_H
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "wo_heap.h"
#define malloc  wo_malloc
#define calloc  wo_calloc
#define realloc wo_realloc
#define free    wo_free
#define strdup  wo_strdup
#define _strdup wo_strdup
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
#endif
