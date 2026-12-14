#ifndef WO_HEAP_H
#define WO_HEAP_H

#include <stddef.h>
#include <stdint.h>

/* A small first-fit heap over one or more blocks of memory (on the Wii: MLOAD's
 * 512 KB module area plus the IOS memory the module maps). Not thread-safe: one
 * thread at a time (the frame thread, or the network thread while it parses
 * game data and the frame thread stays out). */
void   wo_heap_init(void *mem, size_t size);
int    wo_heap_add(void *mem, size_t size);   /* one more piece; 0 if refused */
void  *wo_malloc(size_t n);
void  *wo_calloc(size_t n, size_t m);
void  *wo_realloc(void *p, size_t n);
void   wo_free(void *p);
char  *wo_strdup(const char *s);

typedef struct {
	uint32_t size, used, peak, largest_free, blocks, failures, regions;
} wo_heap_stats;
void wo_heap_get_stats(wo_heap_stats *st);

#endif
