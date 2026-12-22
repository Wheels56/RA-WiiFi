#include <string.h>
#include "count_alloc.h"
ca_stats_t ca_stats;
#ifndef RC_INCREMENTAL_UPD   /* (memref.c defines them then) */
volatile uint32_t g_rc_u1_cursor;
volatile int g_rc_u1_active;
#endif
#define HDR 16
/* MEASURE_WOHEAP: allocate from the Wii-only module's own heap (wo_heap.c) over
 * pieces as big as on the Wii: MLOAD's area, then the mapped IOS blocks in the
 * same order (wo_map.c, WO_MAP_SMALL), so a set that fragments or needs a piece
 * bigger than any block fails here as it would there. */
#include "wo_heap.h"
static int g_wo = -1;
static unsigned g_wo_kb[] = { 288, 256, 388, 96, 148, 228, 128, 256, 560,
                                    16, 16, 44, 52, 64, 44, 36, 40, 32, 60, 44, 24 };
static int wo_on(void) {
  if (g_wo < 0) {
    unsigned i;
    g_wo = getenv("MEASURE_WOHEAP") != NULL;
    if (getenv("MEASURE_RESPHEAP")) g_wo_kb[0] += 96;   /* the download buffer's space joins MLOAD's heap */
    for (i = 0; g_wo && i < sizeof g_wo_kb / sizeof g_wo_kb[0]; i++) {
      size_t n = (size_t)g_wo_kb[i] << 10;
      void* m = malloc(n);
      if (i == 0) wo_heap_init(m, n); else wo_heap_add(m, n);
    }
    if (g_wo && getenv("MEASURE_WOEXTRA")) {   /* one more piece, in KB (what-if) */
      size_t n = (size_t)atoi(getenv("MEASURE_WOEXTRA")) << 10;
      wo_heap_add(malloc(n), n);
    }
  }
  return g_wo;
}
#define RMALLOC(n)     (wo_on() ? wo_malloc(n) : malloc(n))
#define RREALLOC(p, n) (wo_on() ? wo_realloc(p, n) : realloc(p, n))
#define RFREE(p)       (wo_on() ? wo_free(p) : free(p))
static void note(size_t n) {
  ca_stats.cur += n; ca_stats.calls++;
  if (ca_stats.cur > ca_stats.peak) ca_stats.peak = ca_stats.cur;
  if (n > ca_stats.biggest) ca_stats.biggest = n;
}
void* ca_malloc(size_t n) {
  unsigned char* p = RMALLOC(n + HDR);
  if (!p) return NULL;
  *(size_t*)p = n; note(n); return p + HDR;
}
void* ca_calloc(size_t n, size_t s) {
  void* p = ca_malloc(n * s);
  if (p) memset(p, 0, n * s);
  return p;
}
void ca_free(void* q) {
  unsigned char* p;
  if (!q) return;
  p = (unsigned char*)q - HDR; ca_stats.cur -= *(size_t*)p; RFREE(p);
}
void* ca_realloc(void* q, size_t n) {
  unsigned char* p;
  size_t old;
  if (!q) return ca_malloc(n);
  p = (unsigned char*)q - HDR; old = *(size_t*)p;
  p = RREALLOC(p, n + HDR);
  if (!p) return NULL;
  *(size_t*)p = n; ca_stats.cur -= old; note(n); ca_stats.calls--; ca_stats.calls++;
  return p + HDR;
}
char* ca_strdup(const char* s) {
  size_t n = strlen(s) + 1; char* d = ca_malloc(n);
  if (d) memcpy(d, s, n);
  return d;
}
