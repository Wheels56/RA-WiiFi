#include <string.h>
#include "count_alloc.h"
ca_stats_t ca_stats;
volatile uint32_t g_rc_u1_cursor;
volatile int g_rc_u1_active;
#define HDR 16
static void note(size_t n) {
  ca_stats.cur += n; ca_stats.calls++;
  if (ca_stats.cur > ca_stats.peak) ca_stats.peak = ca_stats.cur;
  if (n > ca_stats.biggest) ca_stats.biggest = n;
}
void* ca_malloc(size_t n) {
  unsigned char* p = malloc(n + HDR);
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
  p = (unsigned char*)q - HDR; ca_stats.cur -= *(size_t*)p; free(p);
}
void* ca_realloc(void* q, size_t n) {
  unsigned char* p;
  size_t old;
  if (!q) return ca_malloc(n);
  p = (unsigned char*)q - HDR; old = *(size_t*)p;
  p = realloc(p, n + HDR);
  if (!p) return NULL;
  *(size_t*)p = n; ca_stats.cur -= old; note(n); ca_stats.calls--; ca_stats.calls++;
  return p + HDR;
}
char* ca_strdup(const char* s) {
  size_t n = strlen(s) + 1; char* d = ca_malloc(n);
  if (d) memcpy(d, s, n);
  return d;
}
